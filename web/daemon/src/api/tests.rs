//! Router-level tests: the security-critical layer (session → permission →
//! CSRF) exercised end-to-end with `tower::ServiceExt::oneshot` over an
//! in-memory store, with no real hub. A request that clears the gate but needs
//! the hub fails with 502 (the socket does not exist), which is how these tests
//! tell "passed the gate" from "blocked by it" (401/403).

use std::net::SocketAddr;
use std::sync::{Arc, Mutex};

use axum::body::Body;
use axum::extract::ConnectInfo;
use axum::http::{Method, Request, StatusCode};
use tower::ServiceExt;

use crate::auth::store::{AuthStore, SessionTokens};
use crate::auth::Permission;
use crate::login_limiter::LoginLimiter;

use super::{router, AppState};

fn make_state() -> AppState {
    AppState {
        hub: Arc::new(crate::hub_socket::HubSessions::new("/tmp/canhub-no-such-hub.sock")),
        telemetry: crate::telemetry::channel(),
        live_views: crate::live::view_permits(),
        auth: Arc::new(Mutex::new(AuthStore::open_in_memory().unwrap())),
        login_limiter: Arc::new(Mutex::new(LoginLimiter::default())),
        secure_cookies: false,
        trusted_proxy: false,
    }
}

/// Seed a user in its own group holding `permissions`, return a live session.
fn seed_session(state: &AppState, name: &str, permissions: &[Permission]) -> SessionTokens {
    let store = state.auth.lock().unwrap();
    let user = store.create_user(name, "password1", true).unwrap();
    let group = store.create_group(&format!("g-{name}")).unwrap();
    store.set_group_permissions(group, permissions).unwrap();
    store.add_user_to_group(user, group).unwrap();
    store.create_session(user).unwrap()
}

fn request(method: Method, path: &str, session: Option<&SessionTokens>, csrf: bool) -> Request<Body> {
    build_request(method, path, session, csrf, None)
}

fn json_request(method: Method, path: &str, body: &str) -> Request<Body> {
    build_request(method, path, None, false, Some(body.to_string()))
}

fn build_request(
    method: Method,
    path: &str,
    session: Option<&SessionTokens>,
    csrf: bool,
    json: Option<String>,
) -> Request<Body> {
    let mut builder = Request::builder().method(method).uri(path);
    if let Some(session) = session {
        builder = builder.header("cookie", format!("canhub_session={}", session.session_token));
        if csrf {
            builder = builder.header("x-csrf-token", session.csrf_token.clone());
        }
    }
    let body = match json {
        Some(json) => {
            builder = builder.header("content-type", "application/json");
            Body::from(json)
        }
        None => Body::empty(),
    };
    let mut request = builder.body(body).unwrap();
    request.extensions_mut().insert(ConnectInfo("127.0.0.1:9000".parse::<SocketAddr>().unwrap()));
    request
}

async fn status_of(state: AppState, request: Request<Body>) -> StatusCode {
    router(state, None).oneshot(request).await.unwrap().status()
}

#[tokio::test]
async fn unauthenticated_request_is_401() {
    let state = make_state();
    let code = status_of(state, request(Method::GET, "/api/status", None, false)).await;
    assert_eq!(code, StatusCode::UNAUTHORIZED);
}

#[tokio::test]
async fn wrong_permission_is_403() {
    let state = make_state();
    let session = seed_session(&state, "viewer", &[Permission::ViewsRead]);
    let code = status_of(state, request(Method::GET, "/api/users", Some(&session), false)).await;
    assert_eq!(code, StatusCode::FORBIDDEN);
}

#[tokio::test]
async fn correct_permission_clears_the_gate() {
    let state = make_state();
    let session = seed_session(&state, "viewer", &[Permission::ViewsRead]);
    // Passes the gate, then fails reaching the (absent) hub → 502, not 401/403.
    let code = status_of(state, request(Method::GET, "/api/status", Some(&session), false)).await;
    assert_eq!(code, StatusCode::BAD_GATEWAY);
}

#[tokio::test]
async fn users_manage_route_returns_data() {
    let state = make_state();
    let session = seed_session(&state, "admin", &[Permission::UsersManage]);
    // /api/users is served from the store, not the hub, so it succeeds.
    let code = status_of(state, request(Method::GET, "/api/users", Some(&session), false)).await;
    assert_eq!(code, StatusCode::OK);
}

#[tokio::test]
async fn pins_permission_maps_to_pins_routes() {
    let state = make_state();
    let pinner = seed_session(&state, "pinner", &[Permission::PinsManage]);
    let viewer = seed_session(&state, "viewer", &[Permission::ViewsRead]);
    assert_eq!(
        status_of(state.clone(), request(Method::GET, "/api/pins", Some(&pinner), false)).await,
        StatusCode::BAD_GATEWAY
    );
    assert_eq!(
        status_of(state, request(Method::GET, "/api/pins", Some(&viewer), false)).await,
        StatusCode::FORBIDDEN
    );
}

#[tokio::test]
async fn bridges_permission_maps_to_bridge_routes() {
    let state = make_state();
    let bridger = seed_session(&state, "bridger", &[Permission::BridgesManage]);
    let viewer = seed_session(&state, "viewer", &[Permission::ViewsRead]);
    assert_eq!(
        status_of(state.clone(), request(Method::GET, "/api/bridges", Some(&bridger), false)).await,
        StatusCode::BAD_GATEWAY
    );
    assert_eq!(
        status_of(state, request(Method::GET, "/api/bridges", Some(&viewer), false)).await,
        StatusCode::FORBIDDEN
    );
}

#[tokio::test]
async fn rejected_list_needs_the_pins_permission() {
    let state = make_state();
    let pinner = seed_session(&state, "pinner", &[Permission::PinsManage]);
    let viewer = seed_session(&state, "viewer", &[Permission::ViewsRead]);
    assert_eq!(
        status_of(state.clone(), request(Method::GET, "/api/rejected", Some(&pinner), false)).await,
        StatusCode::BAD_GATEWAY
    );
    assert_eq!(
        status_of(state, request(Method::GET, "/api/rejected", Some(&viewer), false)).await,
        StatusCode::FORBIDDEN
    );
}

#[tokio::test]
async fn mutation_requires_csrf_token() {
    let state = make_state();
    let session = seed_session(&state, "kicker", &[Permission::PeersKick]);
    assert_eq!(
        status_of(state.clone(), request(Method::POST, "/api/peers/1/kick", Some(&session), false)).await,
        StatusCode::FORBIDDEN
    );
    // With the CSRF header the gate passes; the absent hub then yields 502.
    assert_eq!(
        status_of(state, request(Method::POST, "/api/peers/1/kick", Some(&session), true)).await,
        StatusCode::BAD_GATEWAY
    );
}

#[tokio::test]
async fn setup_is_public_then_conflicts() {
    let state = make_state();
    let first = status_of(state.clone(), json_request(Method::POST, "/api/setup", r#"{"name":"root","password":"password1"}"#)).await;
    assert_eq!(first, StatusCode::OK);
    let second = status_of(state, json_request(Method::POST, "/api/setup", r#"{"name":"root2","password":"password1"}"#)).await;
    assert_eq!(second, StatusCode::CONFLICT);
}

#[tokio::test]
async fn unknown_api_route_is_404_not_spa() {
    let state = make_state();
    let session = seed_session(&state, "admin", &[Permission::UsersManage]);
    let code = status_of(state, request(Method::GET, "/api/does-not-exist", Some(&session), false)).await;
    assert_eq!(code, StatusCode::NOT_FOUND);
}

fn json_with_session(method: Method, path: &str, session: &SessionTokens, json: &str) -> Request<Body> {
    build_request(method, path, Some(session), true, Some(json.to_string()))
}

#[tokio::test]
async fn self_password_change_requires_authentication() {
    let state = make_state();
    let code = status_of(state, json_request(Method::POST, "/api/auth/password", r#"{"currentPassword":"x","newPassword":"newpassword"}"#)).await;
    assert_eq!(code, StatusCode::UNAUTHORIZED);
}

#[tokio::test]
async fn self_password_change_checks_current_password() {
    let state = make_state();
    let session = seed_session(&state, "u", &[Permission::ViewsRead]);
    let wrong = json_with_session(Method::POST, "/api/auth/password", &session, r#"{"currentPassword":"wrong","newPassword":"newpassword"}"#);
    assert_eq!(status_of(state.clone(), wrong).await, StatusCode::BAD_REQUEST);
    let right = json_with_session(Method::POST, "/api/auth/password", &session, r#"{"currentPassword":"password1","newPassword":"newpassword"}"#);
    assert_eq!(status_of(state, right).await, StatusCode::OK);
}

#[tokio::test]
async fn admin_password_reset_needs_users_manage() {
    let state = make_state();
    let admin = seed_session(&state, "admin", &[Permission::UsersManage]);
    let viewer = seed_session(&state, "viewer", &[Permission::ViewsRead]);
    let target = {
        let store = state.auth.lock().unwrap();
        store.create_user("target", "password1", true).unwrap()
    };
    let path = format!("/api/users/{target}/password");
    let denied = json_with_session(Method::POST, &path, &viewer, r#"{"password":"newpassword"}"#);
    assert_eq!(status_of(state.clone(), denied).await, StatusCode::FORBIDDEN);
    let ok = json_with_session(Method::POST, &path, &admin, r#"{"password":"newpassword"}"#);
    assert_eq!(status_of(state, ok).await, StatusCode::OK);
}

#[tokio::test]
async fn responses_carry_security_headers() {
    let response =
        router(make_state(), None).oneshot(request(Method::GET, "/healthz", None, false)).await.unwrap();
    let headers = response.headers();
    assert_eq!(headers.get("x-frame-options").unwrap(), "DENY");
    assert_eq!(headers.get("x-content-type-options").unwrap(), "nosniff");
    assert_eq!(headers.get("referrer-policy").unwrap(), "no-referrer");
    assert!(headers.get("content-security-policy").is_some());
}

#[tokio::test]
async fn router_builds_without_route_conflicts() {
    let _ = router(make_state(), None);
}

#[tokio::test]
async fn replacing_a_pin_needs_the_pins_permission() {
    let state = make_state();
    let pinner = seed_session(&state, "pinner", &[Permission::PinsManage]);
    let viewer = seed_session(&state, "viewer", &[Permission::ViewsRead]);
    let body = r#"{"fingerprintHex":"ab12cd"}"#;

    let as_pinner = status_of(state.clone(), json_with_session(Method::PUT, "/api/pins/truck42", &pinner, body)).await;
    let as_viewer = status_of(state, json_with_session(Method::PUT, "/api/pins/truck42", &viewer, body)).await;

    assert_eq!(as_pinner, StatusCode::BAD_GATEWAY);
    assert_eq!(as_viewer, StatusCode::FORBIDDEN);
}

fn last_audit_target(state: &AppState) -> String {
    let store = state.auth.lock().unwrap();
    store.list_audit(1).unwrap().remove(0).target
}

#[tokio::test]
async fn an_audited_acl_change_records_its_subject_object_and_level() {
    let state = make_state();
    let admin = seed_session(&state, "acler", &[Permission::AclManage]);
    let body = r#"{"fingerprintHex":"ab12","agentName":"truck42","interfaceName":"can0","level":"rw"}"#;

    status_of(state.clone(), json_with_session(Method::POST, "/api/acls", &admin, body)).await;
    let target = last_audit_target(&state);

    assert!(target.starts_with("/api/acls "));
    assert!(target.contains("truck42"));
    assert!(target.contains("ab12"));
    assert!(target.contains(r#""level":"rw""#));
}

#[tokio::test]
async fn an_audited_user_creation_never_records_the_password() {
    let state = make_state();
    let admin = seed_session(&state, "manager", &[Permission::UsersManage]);
    let body = r#"{"name":"ana","password":"hunter2pass"}"#;

    status_of(state.clone(), json_with_session(Method::POST, "/api/users", &admin, body)).await;
    let target = last_audit_target(&state);

    assert!(target.contains("ana"));
    assert!(!target.contains("hunter2pass"));
}

const WEBSOCKET_CLOSE_OPCODE: u8 = 0x8;
const SESSION_END_WAIT: std::time::Duration = std::time::Duration::from_secs(5);

/// A bare WebSocket handshake over TCP: enough to watch the server's frames.
async fn open_socket(address: SocketAddr, path: &str, session: &SessionTokens) -> tokio::net::TcpStream {
    use tokio::io::{AsyncReadExt, AsyncWriteExt};

    let mut stream = tokio::net::TcpStream::connect(address).await.unwrap();
    let handshake = format!(
        "GET {path} HTTP/1.1\r\nHost: {address}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n\
         Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\
         Cookie: canhub_session={}\r\n\r\n",
        session.session_token
    );
    stream.write_all(handshake.as_bytes()).await.unwrap();
    let mut response = Vec::new();
    while !response.ends_with(b"\r\n\r\n") {
        response.push(stream.read_u8().await.unwrap());
    }
    assert!(String::from_utf8_lossy(&response).starts_with("HTTP/1.1 101"));
    stream
}

async fn next_frame_opcode(stream: &mut tokio::net::TcpStream) -> u8 {
    use tokio::io::AsyncReadExt;

    let first = stream.read_u8().await.unwrap();
    first & 0x0f
}

async fn serve(state: AppState) -> SocketAddr {
    let listener = tokio::net::TcpListener::bind("127.0.0.1:0").await.unwrap();
    let address = listener.local_addr().unwrap();
    let app = router(state, None).into_make_service_with_connect_info::<SocketAddr>();
    tokio::spawn(async move { axum::serve(listener, app).await.unwrap() });
    address
}

#[tokio::test]
async fn the_telemetry_socket_closes_once_its_session_is_revoked() {
    let state = make_state();
    let viewer = seed_session(&state, "watcher", &[Permission::ViewsRead]);
    let address = serve(state.clone()).await;
    let mut socket = open_socket(address, "/api/telemetry/ws", &viewer).await;

    state.auth.lock().unwrap().delete_session(&viewer.session_token).unwrap();
    let opcode = tokio::time::timeout(SESSION_END_WAIT, next_frame_opcode(&mut socket)).await.unwrap();

    assert_eq!(opcode, WEBSOCKET_CLOSE_OPCODE);
}

#[tokio::test]
async fn a_name_too_long_for_the_wire_is_a_bad_request_before_the_hub() {
    let state = make_state();
    let bridger = seed_session(&state, "bridger", &[Permission::BridgesManage]);
    let body = r#"{"name":"lab","member":{"agentName":"bench","interfaceName":"an-interface-name-far-too-long"}}"#;

    let code = status_of(state, json_with_session(Method::POST, "/api/bridge-groups/members", &bridger, body)).await;

    assert_eq!(code, StatusCode::BAD_REQUEST);
}

const LIVE_PATH: &str = "/api/frames/ws?agentName=bench&interfaceName=can0";

#[tokio::test]
async fn seeing_the_views_does_not_give_access_to_the_frames() {
    let state = make_state();
    let viewer = seed_session(&state, "viewer", &[Permission::ViewsRead]);

    let code = status_of(state, request(Method::GET, "/api/frames/buses", Some(&viewer), false)).await;

    assert_eq!(code, StatusCode::FORBIDDEN);
}

#[tokio::test]
async fn frames_read_alone_reaches_the_bus_list() {
    let state = make_state();
    let reader = seed_session(&state, "reader", &[Permission::FramesRead]);

    let code = status_of(state, request(Method::GET, "/api/frames/buses", Some(&reader), false)).await;

    assert_eq!(code, StatusCode::BAD_GATEWAY);
}

#[tokio::test]
async fn a_live_view_with_the_hub_down_closes_its_socket() {
    let state = make_state();
    let reader = seed_session(&state, "reader", &[Permission::FramesRead]);
    let address = serve(state).await;

    let mut socket = open_socket(address, LIVE_PATH, &reader).await;
    let opcode = tokio::time::timeout(SESSION_END_WAIT, next_frame_opcode(&mut socket)).await.unwrap();

    assert_eq!(opcode, WEBSOCKET_CLOSE_OPCODE);
}
