//! The request handlers: read views, mutating actions, the telemetry
//! WebSocket, authentication, and user/group management.

use std::collections::HashSet;
use std::net::SocketAddr;
use std::time::Duration;

use axum::extract::ws::{close_code, CloseFrame, Message, WebSocket, WebSocketUpgrade};
use axum::extract::{ConnectInfo, Path, State};
use axum::http::header::SET_COOKIE;
use axum::http::{HeaderMap, HeaderValue, StatusCode};
use axum::response::{IntoResponse, Response};
use axum::{Extension, Json};
use tokio::sync::broadcast;

use crate::auth::password::verify_password;
use crate::auth::store::Credential;
use crate::auth::Permission;
use crate::protocol::admin::{
    AclLevel, BridgeEndpoint, CanFilter, BRIDGE_FILTERS_MAX, ConfigureOp, ConfigureReply, InterfaceSettings, CONFIGURE_STATUS_OK, SETTING_BITRATE, GROUP_MEMBER_BOTH, GROUP_MEMBER_FILTERS_MAX, GROUP_MEMBER_RECEIVES, GROUP_MEMBER_SENDS,
};
use crate::telemetry::TelemetryFrame;

use super::dtos::*;
use super::error::{ApiError, ErrorBody};
use super::middleware::{client_limiter_key, cookie_value, CurrentUser, SESSION_COOKIE};
use super::names;
use super::{with_admin, with_auth, AppState};

pub(crate) async fn healthz() -> &'static str {
    "ok"
}

// ------------------------------------------------------------ read views

pub(crate) async fn status(State(state): State<AppState>) -> Result<Json<StatusDto>, ApiError> {
    let (status, peers, interfaces) = with_admin(&state, |client| Ok((client.status()?, client.peers()?, client.interfaces()?))).await?;
    Ok(Json(StatusDto::from_views(status, &peers, &interfaces)))
}

pub(crate) async fn peers(State(state): State<AppState>) -> Result<Json<Vec<PeerDto>>, ApiError> {
    let entries = with_admin(&state, |client| client.peers()).await?;
    Ok(Json(entries.into_iter().filter(is_listed_peer).map(PeerDto::from).collect()))
}

pub(crate) async fn agents(State(state): State<AppState>) -> Result<Json<Vec<AgentDto>>, ApiError> {
    let (entries, pins) = with_admin(&state, |client| Ok((client.agents("")?, client.pins()?))).await?;
    Ok(Json(entries.into_iter().map(|entry| AgentDto::new(entry, &pins)).collect()))
}

pub(crate) async fn clients(State(state): State<AppState>) -> Result<Json<Vec<ClientDto>>, ApiError> {
    let entries = with_admin(&state, |client| client.clients("")).await?;
    Ok(Json(entries.into_iter().map(ClientDto::from).collect()))
}

pub(crate) async fn interfaces(State(state): State<AppState>) -> Result<Json<Vec<InterfaceDto>>, ApiError> {
    let entries = with_admin(&state, |client| client.interfaces()).await?;
    Ok(Json(entries.into_iter().map(InterfaceDto::from).collect()))
}

pub(crate) async fn acls(State(state): State<AppState>) -> Result<Json<Vec<AclDto>>, ApiError> {
    let entries = with_admin(&state, |client| client.acl_list()).await?;
    Ok(Json(entries.into_iter().map(AclDto::from).collect()))
}

pub(crate) async fn bridges(State(state): State<AppState>) -> Result<Json<Vec<BridgeDto>>, ApiError> {
    let entries = with_admin(&state, |client| client.bridges()).await?;
    Ok(Json(entries.into_iter().map(BridgeDto::from).collect()))
}

pub(crate) async fn bridge_groups(State(state): State<AppState>) -> Result<Json<Vec<BridgeGroupDto>>, ApiError> {
    let entries = with_admin(&state, |client| client.groups()).await?;
    Ok(Json(entries.into_iter().map(BridgeGroupDto::from).collect()))
}

pub(crate) async fn pins(State(state): State<AppState>) -> Result<Json<Vec<PinDto>>, ApiError> {
    let entries = with_admin(&state, |client| client.pins()).await?;
    Ok(Json(entries.into_iter().map(PinDto::from).collect()))
}

pub(crate) async fn rejected(State(state): State<AppState>) -> Result<Json<Vec<RejectedDto>>, ApiError> {
    let entries = with_admin(&state, |client| client.rejected()).await?;
    Ok(Json(entries.into_iter().map(RejectedDto::from).collect()))
}

// --------------------------------------------------------------- actions

pub(crate) async fn kick_peer(State(state): State<AppState>, Path(id): Path<String>) -> ActionResponse {
    let peer_id = parse_peer_id(&id)?;
    action(with_admin(&state, move |client| client.kick_peer(peer_id)).await?)
}

pub(crate) async fn kick_agent(State(state): State<AppState>, Path(name): Path<String>) -> ActionResponse {
    names::agent(&name)?;
    action(with_admin(&state, move |client| client.kick_agent(&name)).await?)
}

pub(crate) async fn pin_add(State(state): State<AppState>, Json(body): Json<PinAddBody>) -> ActionResponse {
    names::agent(&body.agent_name)?;
    names::fingerprint(&body.fingerprint_hex)?;
    action(with_admin(&state, move |client| client.pin_add(&body.agent_name, &body.fingerprint_hex)).await?)
}

pub(crate) async fn pin_replace(
    State(state): State<AppState>,
    Path(name): Path<String>,
    Json(body): Json<PinReplaceBody>,
) -> ActionResponse {
    names::agent(&name)?;
    names::fingerprint(&body.fingerprint_hex)?;
    action(with_admin(&state, move |client| client.pin_replace(&name, &body.fingerprint_hex)).await?)
}

pub(crate) async fn pin_delete(State(state): State<AppState>, Path(name): Path<String>) -> ActionResponse {
    names::agent(&name)?;
    action(with_admin(&state, move |client| client.pin_delete(&name)).await?)
}

pub(crate) async fn acl_set(State(state): State<AppState>, Json(body): Json<AclBody>) -> ActionResponse {
    acl_names(&body)?;
    let level = parse_level(&body.level)?;
    action(
        with_admin(&state, move |client| {
            client.acl_set(&body.fingerprint_hex, &body.agent_name, &body.interface_name, level)
        })
        .await?,
    )
}

pub(crate) async fn acl_revoke(State(state): State<AppState>, Json(body): Json<AclBody>) -> ActionResponse {
    acl_names(&body)?;
    action(
        with_admin(&state, move |client| {
            client.acl_revoke(&body.fingerprint_hex, &body.agent_name, &body.interface_name)
        })
        .await?,
    )
}

pub(crate) async fn bridge_set(State(state): State<AppState>, Json(body): Json<BridgeBody>) -> ActionResponse {
    names::endpoint(&body.source)?;
    names::endpoint(&body.destination)?;
    if body.filters.len() > BRIDGE_FILTERS_MAX {
        return Err(ApiError::BadRequest(format!("a bridge takes at most {BRIDGE_FILTERS_MAX} filters")));
    }
    let source = BridgeEndpoint::from(body.source);
    let destination = BridgeEndpoint::from(body.destination);
    let filters: Vec<CanFilter> = body.filters.into_iter().map(CanFilter::from).collect();
    bridged(with_admin(&state, move |client| client.bridge_set(&source, &destination, &filters)).await?)
}

pub(crate) async fn bridge_delete(State(state): State<AppState>, Json(body): Json<BridgeDeleteBody>) -> ActionResponse {
    names::endpoint(&body.source)?;
    names::endpoint(&body.destination)?;
    let source = BridgeEndpoint::from(body.source);
    let destination = BridgeEndpoint::from(body.destination);
    bridged(with_admin(&state, move |client| client.bridge_delete(&source, &destination)).await?)
}

pub(crate) async fn bridge_group_set(State(state): State<AppState>, Json(body): Json<BridgeGroupBody>) -> ActionResponse {
    names::group(&body.name)?;
    if body.filters.len() > BRIDGE_FILTERS_MAX {
        return Err(ApiError::BadRequest(format!("a group takes at most {BRIDGE_FILTERS_MAX} filters")));
    }
    let filters: Vec<CanFilter> = body.filters.into_iter().map(CanFilter::from).collect();
    grouped(with_admin(&state, move |client| client.group_set(&body.name, &filters)).await?)
}

pub(crate) async fn bridge_group_delete(State(state): State<AppState>, Json(body): Json<BridgeGroupNameBody>) -> ActionResponse {
    names::group(&body.name)?;
    grouped(with_admin(&state, move |client| client.group_delete(&body.name)).await?)
}

pub(crate) async fn bridge_group_join(State(state): State<AppState>, Json(body): Json<BridgeGroupMemberBody>) -> ActionResponse {
    names::group(&body.name)?;
    names::endpoint(&body.member)?;
    if body.filters.len() > GROUP_MEMBER_FILTERS_MAX {
        return Err(ApiError::BadRequest(format!("a member takes at most {GROUP_MEMBER_FILTERS_MAX} filters")));
    }
    let direction = parse_member_direction(body.direction.as_deref())?;
    let member = BridgeEndpoint::from(body.member);
    let filters: Vec<CanFilter> = body.filters.into_iter().map(CanFilter::from).collect();
    grouped(with_admin(&state, move |client| client.group_join(&body.name, &member, direction, &filters)).await?)
}

pub(crate) async fn bridge_group_leave(State(state): State<AppState>, Json(body): Json<BridgeGroupMemberBody>) -> ActionResponse {
    names::group(&body.name)?;
    names::endpoint(&body.member)?;
    let member = BridgeEndpoint::from(body.member);
    grouped(with_admin(&state, move |client| client.group_leave(&body.name, &member)).await?)
}

fn acl_names(body: &AclBody) -> Result<(), ApiError> {
    names::fingerprint(&body.fingerprint_hex)?;
    names::bus(&body.agent_name, &body.interface_name)
}

fn parse_member_direction(raw: Option<&str>) -> Result<u8, ApiError> {
    match raw {
        None | Some("both") => Ok(GROUP_MEMBER_BOTH),
        Some("sends") => Ok(GROUP_MEMBER_SENDS),
        Some("receives") => Ok(GROUP_MEMBER_RECEIVES),
        Some(other) => Err(ApiError::BadRequest(format!("direction must be both, sends or receives, got {other}"))),
    }
}

fn grouped(status: u8) -> ActionResponse {
    if status != 0 {
        return Err(ApiError::Group(status));
    }
    Ok(Json(ActionResult { ok: true }))
}

fn bridged(status: u8) -> ActionResponse {
    if status != 0 {
        return Err(ApiError::Bridge(status));
    }
    Ok(Json(ActionResult { ok: true }))
}

/// Classic CAN tops out at 1 Mbit/s; anything above is a typo or an attempt to
/// wedge the interface, and 0 would silently mean "leave it unset".
const MAX_CLASSIC_CAN_BITRATE: u32 = 1_000_000;

fn checked_settings(settings: InterfaceSettings) -> Result<InterfaceSettings, ApiError> {
    let bitrate = settings.bitrate;
    if settings.fields & SETTING_BITRATE != 0 && (bitrate == 0 || bitrate > MAX_CLASSIC_CAN_BITRATE) {
        return Err(ApiError::BadRequest(format!("bitrate must be 1..={MAX_CLASSIC_CAN_BITRATE}, got {bitrate}")));
    }
    Ok(settings)
}

pub(crate) async fn interface_config(
    State(state): State<AppState>,
    Json(body): Json<InterfaceConfigBody>,
) -> Result<Json<InterfaceSettingsDto>, ApiError> {
    names::bus(&body.agent_name, &body.interface_name)?;
    let settings = checked_settings(body.settings.to_settings().map_err(ApiError::BadRequest)?)?;
    configured(
        with_admin(&state, move |client| {
            client.configure(&body.agent_name, &body.interface_name, ConfigureOp::Apply, &settings)
        })
        .await?,
    )
}

pub(crate) async fn interface_settings(
    State(state): State<AppState>,
    Path((agent_name, interface_name)): Path<(String, String)>,
) -> Result<Json<InterfaceSettingsDto>, ApiError> {
    names::bus(&agent_name, &interface_name)?;
    configured(
        with_admin(&state, move |client| {
            client.configure(&agent_name, &interface_name, ConfigureOp::Query, &InterfaceSettings::default())
        })
        .await?,
    )
}

fn configured(reply: ConfigureReply) -> Result<Json<InterfaceSettingsDto>, ApiError> {
    if reply.status != CONFIGURE_STATUS_OK {
        return Err(ApiError::Configure { status: reply.status, detail: reply.detail });
    }
    Ok(Json(InterfaceSettingsDto::from(reply.settings)))
}

pub(crate) type ActionResponse = Result<Json<ActionResult>, ApiError>;

/// Map an admin status byte (0 = ok) to the action response.
fn action(status: u8) -> ActionResponse {
    if status == 0 {
        Ok(Json(ActionResult { ok: true }))
    } else {
        Err(ApiError::HubRejected(status))
    }
}

fn parse_peer_id(raw: &str) -> Result<u32, ApiError> {
    let parsed = if let Some(hex) = raw.strip_prefix("0x") {
        u32::from_str_radix(hex, 16)
    } else {
        raw.parse::<u32>()
    };
    parsed.map_err(|_| ApiError::BadRequest(format!("invalid peer id: {raw}")))
}

fn parse_level(raw: &str) -> Result<AclLevel, ApiError> {
    match raw {
        "none" => Ok(AclLevel::None),
        "r" => Ok(AclLevel::Read),
        "rw" => Ok(AclLevel::ReadWrite),
        "rwa" => Ok(AclLevel::ReadWriteAdmin),
        other => Err(ApiError::BadRequest(format!("invalid level: {other} (none|r|rw|rwa)"))),
    }
}

// ------------------------------------------------------------- telemetry

/// How often an open telemetry socket re-checks the session it was opened
/// with: a logout, a password change or an expiry closes it within this.
const TELEMETRY_SESSION_RECHECK: Duration = Duration::from_secs(1);

/// Telemetry WebSocket: subscribe to the shared broadcast and forward each
/// frame as JSON. One poll loop fills the broadcast for every subscriber.
pub(crate) async fn telemetry_ws(ws: WebSocketUpgrade, State(state): State<AppState>, headers: HeaderMap) -> Response {
    let receiver = state.telemetry.subscribe();
    let token = cookie_value(&headers, SESSION_COOKIE).unwrap_or_default();
    ws.on_upgrade(move |socket| telemetry_stream(socket, receiver, state, token))
}

async fn telemetry_stream(
    mut socket: WebSocket,
    mut receiver: broadcast::Receiver<std::sync::Arc<TelemetryFrame>>,
    state: AppState,
    token: String,
) {
    let mut recheck = tokio::time::interval(TELEMETRY_SESSION_RECHECK);
    loop {
        tokio::select! {
            received = receiver.recv() => match received {
                Ok(frame) => {
                    let Ok(json) = serde_json::to_string(&*frame) else { continue };
                    if socket.send(Message::Text(json.into())).await.is_err() {
                        return;
                    }
                }
                // Slow subscriber fell behind: skip to the latest, do not disconnect.
                Err(broadcast::error::RecvError::Lagged(_)) => continue,
                Err(broadcast::error::RecvError::Closed) => return,
            },
            _ = recheck.tick() => {
                if !session_alive(&state, &token).await {
                    close_ended_session(socket).await;
                    return;
                }
            }
        }
    }
}

async fn session_alive(state: &AppState, token: &str) -> bool {
    let token = token.to_string();
    matches!(with_auth(state, move |store| store.validate_session(&token)).await, Ok(Some(_)))
}

async fn close_ended_session(mut socket: WebSocket) {
    let frame = CloseFrame { code: close_code::POLICY, reason: "session ended".into() };
    let _ = socket.send(Message::Close(Some(frame))).await;
}

// ------------------------------------------------------------------ auth

fn permission_names(permissions: &HashSet<Permission>) -> Vec<String> {
    let mut names: Vec<String> = permissions.iter().map(|p| p.as_str().to_string()).collect();
    names.sort();
    names
}

pub(crate) async fn auth_state(
    State(state): State<AppState>,
    headers: HeaderMap,
) -> Result<Json<AuthStateDto>, ApiError> {
    let needs_bootstrap = with_auth(&state, |store| store.user_count()).await? == 0;
    let anonymous = || {
        Json(AuthStateDto {
            needs_bootstrap,
            authenticated: false,
            user: None,
            permissions: vec![],
            csrf_token: None,
        })
    };

    let Some(token) = cookie_value(&headers, SESSION_COOKIE) else { return Ok(anonymous()) };
    let Some(session) = with_auth(&state, move |store| store.validate_session(&token)).await? else {
        return Ok(anonymous());
    };
    let user_id = session.user_id;
    let name = with_auth(&state, move |store| store.user_name(user_id)).await?;
    let permissions = with_auth(&state, move |store| store.effective_permissions(user_id)).await?;
    Ok(Json(AuthStateDto {
        needs_bootstrap,
        authenticated: true,
        user: name,
        permissions: permission_names(&permissions),
        csrf_token: Some(session.csrf_token),
    }))
}

pub(crate) async fn login(
    State(state): State<AppState>,
    ConnectInfo(remote): ConnectInfo<SocketAddr>,
    headers: HeaderMap,
    Json(body): Json<Credentials>,
) -> Result<Response, ApiError> {
    let Credentials { name, password } = body;
    let client_key = client_limiter_key(state.trusted_proxy, &headers, remote);
    let user_key = format!("user:{name}");
    let now = std::time::Instant::now();
    let blocked = {
        let mut limiter = state.login_limiter.lock().expect("limiter poisoned");
        !limiter.allowed(&client_key, now) || !limiter.allowed(&user_key, now)
    };
    if blocked {
        record_audit(&state, None, &name, "LOGIN", "/api/login", 429).await;
        return Ok((StatusCode::TOO_MANY_REQUESTS, Json(ErrorBody { error: "too many attempts".into() }))
            .into_response());
    }

    let verify_name = name.clone();
    let credential = with_auth(&state, move |store| store.credential(&verify_name)).await?;
    let user_id = verify_credential(credential, password).await;
    let Some(user_id) = user_id else {
        {
            let mut limiter = state.login_limiter.lock().expect("limiter poisoned");
            limiter.record_failure(&client_key, now);
            limiter.record_failure(&user_key, now);
        }
        record_audit(&state, None, &name, "LOGIN", "/api/login", 401).await;
        return Ok((StatusCode::UNAUTHORIZED, Json(ErrorBody { error: "invalid credentials".into() })).into_response());
    };
    {
        let mut limiter = state.login_limiter.lock().expect("limiter poisoned");
        limiter.record_success(&client_key);
        limiter.record_success(&user_key);
    }
    record_audit(&state, Some(user_id), &name, "LOGIN", "/api/login", 200).await;

    let tokens = with_auth(&state, move |store| store.create_session(user_id)).await?;
    let permissions = with_auth(&state, move |store| store.effective_permissions(user_id)).await?;
    Ok(session_response(
        &state,
        &tokens.session_token,
        AuthStateDto {
            needs_bootstrap: false,
            authenticated: true,
            user: Some(name),
            permissions: permission_names(&permissions),
            csrf_token: Some(tokens.csrf_token),
        },
    ))
}

pub(crate) async fn logout(State(state): State<AppState>, headers: HeaderMap) -> Result<Response, ApiError> {
    if let Some(token) = cookie_value(&headers, SESSION_COOKIE) {
        let resolve = token.clone();
        if let Ok(Some(session)) = with_auth(&state, move |store| store.validate_session(&resolve)).await {
            let user_id = session.user_id;
            let actor = with_auth(&state, move |store| store.user_name(user_id))
                .await
                .ok()
                .flatten()
                .unwrap_or_else(|| format!("#{user_id}"));
            record_audit(&state, Some(user_id), &actor, "LOGOUT", "/api/logout", 200).await;
        }
        with_auth(&state, move |store| store.delete_session(&token)).await?;
    }
    let cookie = format!("{SESSION_COOKIE}=; HttpOnly; SameSite=Strict; Path=/; Max-Age=0");
    let mut response = Json(ActionResult { ok: true }).into_response();
    response.headers_mut().insert(SET_COOKIE, HeaderValue::from_str(&cookie).expect("ascii cookie"));
    Ok(response)
}

/// First-run bootstrap: only when there are zero users, create the initial
/// admin (in an `admins` group holding every permission) and log them in.
pub(crate) async fn setup(State(state): State<AppState>, Json(body): Json<Credentials>) -> Result<Response, ApiError> {
    let Credentials { name, password } = body;
    let response_name = name.clone();
    let user_id = with_auth(&state, move |store| store.bootstrap_admin(&name, &password, true)).await?;
    record_audit(&state, Some(user_id), &response_name, "SETUP", "/api/setup", 200).await;
    let tokens = with_auth(&state, move |store| store.create_session(user_id)).await?;
    Ok(session_response(
        &state,
        &tokens.session_token,
        AuthStateDto {
            needs_bootstrap: false,
            authenticated: true,
            user: Some(response_name),
            permissions: Permission::ALL.iter().map(|p| p.as_str().to_string()).collect(),
            csrf_token: Some(tokens.csrf_token),
        },
    ))
}

/// Verify a fetched credential without holding the store lock: argon2 runs on a
/// blocking task so its ~100 ms cost does not serialize concurrent requests.
async fn verify_credential(credential: Option<Credential>, password: String) -> Option<i64> {
    let credential = credential?;
    if !credential.enabled {
        return None;
    }
    let user_id = credential.user_id;
    let hash = credential.password_hash;
    let verified = tokio::task::spawn_blocking(move || verify_password(&password, &hash)).await.unwrap_or(false);
    verified.then_some(user_id)
}

/// Fire-and-forget audit record for the public auth endpoints (the gate
/// middleware audits everything else). A failure to record must not fail login.
async fn record_audit(state: &AppState, actor_id: Option<i64>, actor: &str, action: &str, target: &str, status: u16) {
    let actor = actor.to_string();
    let action = action.to_string();
    let target = target.to_string();
    let _ = with_auth(state, move |store| store.record_audit(actor_id, &actor, &action, &target, status)).await;
}

fn session_response(state: &AppState, token: &str, body: AuthStateDto) -> Response {
    let secure = if state.secure_cookies { "; Secure" } else { "" };
    let cookie = format!("{SESSION_COOKIE}={token}; HttpOnly; SameSite=Strict; Path=/{secure}");
    let mut response = Json(body).into_response();
    response.headers_mut().insert(SET_COOKIE, HeaderValue::from_str(&cookie).expect("ascii cookie"));
    response
}

// ---------------------------------------------------- user/group management

pub(crate) async fn list_permissions() -> Json<Vec<&'static str>> {
    Json(Permission::ALL.iter().map(|p| p.as_str()).collect())
}

pub(crate) async fn list_audit_log(State(state): State<AppState>) -> Result<Json<Vec<AuditDto>>, ApiError> {
    let entries = with_auth(&state, |store| store.list_audit(200)).await?;
    Ok(Json(
        entries
            .into_iter()
            .map(|e| AuditDto { at: e.at, actor: e.actor, action: e.action, target: e.target, status: e.status })
            .collect(),
    ))
}

pub(crate) async fn list_users(State(state): State<AppState>) -> Result<Json<Vec<UserDto>>, ApiError> {
    let users = with_auth(&state, |store| {
        let summaries = store.list_users()?;
        let mut result = Vec::with_capacity(summaries.len());
        for summary in summaries {
            let group_ids = store.user_group_ids(summary.id)?;
            result.push(UserDto { id: summary.id, name: summary.name, enabled: summary.enabled, group_ids });
        }
        Ok(result)
    })
    .await?;
    Ok(Json(users))
}

pub(crate) async fn create_user(State(state): State<AppState>, Json(body): Json<CreateUserBody>) -> ActionResponse {
    with_auth(&state, move |store| store.create_user(&body.name, &body.password, body.enabled)).await?;
    Ok(Json(ActionResult { ok: true }))
}

pub(crate) async fn delete_user(
    State(state): State<AppState>,
    Extension(actor): Extension<CurrentUser>,
    Path(id): Path<i64>,
) -> ActionResponse {
    with_auth(&state, move |store| store.delete_user(actor.0, id)).await?;
    Ok(Json(ActionResult { ok: true }))
}

pub(crate) async fn set_user_enabled(
    State(state): State<AppState>,
    Extension(actor): Extension<CurrentUser>,
    Path(id): Path<i64>,
    Json(body): Json<EnabledBody>,
) -> ActionResponse {
    with_auth(&state, move |store| store.set_user_enabled(actor.0, id, body.enabled)).await?;
    Ok(Json(ActionResult { ok: true }))
}

/// Save an edited user in one step: enabled flag and group memberships apply
/// together or not at all.
pub(crate) async fn update_user(
    State(state): State<AppState>,
    Extension(actor): Extension<CurrentUser>,
    Path(id): Path<i64>,
    Json(body): Json<UserUpdateBody>,
) -> ActionResponse {
    with_auth(&state, move |store| store.update_user(actor.0, id, body.enabled, &body.group_ids)).await?;
    Ok(Json(ActionResult { ok: true }))
}

/// Admin password reset for another user: drops all that user's sessions so
/// they must log in again with the new password.
pub(crate) async fn reset_user_password(
    State(state): State<AppState>,
    Path(id): Path<i64>,
    Json(body): Json<PasswordBody>,
) -> ActionResponse {
    with_auth(&state, move |store| store.update_password(id, &body.password, None)).await?;
    Ok(Json(ActionResult { ok: true }))
}

/// Self-service password change: confirms the current password, then updates
/// and keeps the caller's current session alive while dropping the others.
pub(crate) async fn change_own_password(
    State(state): State<AppState>,
    Extension(actor): Extension<CurrentUser>,
    headers: HeaderMap,
    Json(body): Json<SelfPasswordBody>,
) -> Result<Json<ActionResult>, ApiError> {
    let user_id = actor.0;
    let current = body.current_password;
    let verified = with_auth(&state, move |store| store.verify_user_password(user_id, &current)).await?;
    if !verified {
        return Err(ApiError::BadRequest("current password is incorrect".into()));
    }
    let keep = cookie_value(&headers, SESSION_COOKIE);
    let new_password = body.new_password;
    with_auth(&state, move |store| store.update_password(user_id, &new_password, keep.as_deref())).await?;
    Ok(Json(ActionResult { ok: true }))
}

pub(crate) async fn add_membership(
    State(state): State<AppState>,
    Path(id): Path<i64>,
    Json(body): Json<MembershipBody>,
) -> ActionResponse {
    with_auth(&state, move |store| store.add_user_to_group(id, body.group_id)).await?;
    Ok(Json(ActionResult { ok: true }))
}

pub(crate) async fn remove_membership(
    State(state): State<AppState>,
    Path((id, group_id)): Path<(i64, i64)>,
) -> ActionResponse {
    with_auth(&state, move |store| store.remove_user_from_group(id, group_id)).await?;
    Ok(Json(ActionResult { ok: true }))
}

pub(crate) async fn list_groups(State(state): State<AppState>) -> Result<Json<Vec<GroupDto>>, ApiError> {
    let groups = with_auth(&state, |store| store.list_groups()).await?;
    Ok(Json(
        groups
            .into_iter()
            .map(|g| GroupDto { id: g.id, name: g.name, permissions: g.permissions })
            .collect(),
    ))
}

pub(crate) async fn create_group(State(state): State<AppState>, Json(body): Json<NameBody>) -> ActionResponse {
    with_auth(&state, move |store| store.create_group(&body.name)).await?;
    Ok(Json(ActionResult { ok: true }))
}

pub(crate) async fn delete_group(State(state): State<AppState>, Path(id): Path<i64>) -> ActionResponse {
    with_auth(&state, move |store| store.delete_group(id)).await?;
    Ok(Json(ActionResult { ok: true }))
}

pub(crate) async fn set_group_permissions(
    State(state): State<AppState>,
    Path(id): Path<i64>,
    Json(body): Json<PermissionsBody>,
) -> ActionResponse {
    let mut permissions = Vec::with_capacity(body.permissions.len());
    for name in &body.permissions {
        match Permission::from_str(name) {
            Some(permission) => permissions.push(permission),
            None => return Err(ApiError::BadRequest(format!("unknown permission: {name}"))),
        }
    }
    with_auth(&state, move |store| store.set_group_permissions(id, &permissions)).await?;
    Ok(Json(ActionResult { ok: true }))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn bitrate_zero_or_huge_rejected_only_when_set() {
        let with_bitrate = |bitrate| InterfaceSettings { fields: SETTING_BITRATE, bitrate, ..Default::default() };

        assert!(checked_settings(with_bitrate(0)).is_err());
        assert!(checked_settings(with_bitrate(2_000_000)).is_err());
        assert!(checked_settings(with_bitrate(250_000)).is_ok());
        assert!(checked_settings(InterfaceSettings { fields: crate::protocol::admin::SETTING_LINK, ..Default::default() }).is_ok());
    }

    #[test]
    fn settings_body_names_only_the_fields_it_carries() {
        let body: InterfaceSettingsBody =
            serde_json::from_str(r#"{"bitrate":500000,"samplePoint":0.875,"modes":{"fd":true,"listenOnly":false}}"#).unwrap();

        let settings = body.to_settings().unwrap();

        assert_eq!(settings.bitrate, 500_000);
        assert_eq!(settings.sample_point, 875);
        assert_eq!(settings.ctrlmode_mask, crate::protocol::admin::CTRLMODE_FD | crate::protocol::admin::CTRLMODE_LISTEN_ONLY);
        assert_eq!(settings.ctrlmode_flags, crate::protocol::admin::CTRLMODE_FD);
    }

    #[test]
    fn settings_body_carries_raw_timing_and_termination() {
        let body: InterfaceSettingsBody =
            serde_json::from_str(r#"{"bitTiming":{"tq":125,"propSeg":6,"phaseSeg1":7,"phaseSeg2":2},"termination":120}"#)
                .unwrap();

        let settings = body.to_settings().unwrap();

        assert_eq!(settings.fields, crate::protocol::admin::SETTING_BIT_TIMING | crate::protocol::admin::SETTING_TERMINATION);
        assert_eq!(settings.bit_timing.tq, 125);
        assert_eq!(settings.bit_timing.phase_seg2, 2);
        assert_eq!(settings.bit_timing.sjw, 0);
        assert_eq!(settings.termination, 120);
    }

    #[test]
    fn settings_body_rejects_an_unknown_mode_and_an_empty_request() {
        let unknown: InterfaceSettingsBody = serde_json::from_str(r#"{"modes":{"termination":true}}"#).unwrap();
        let empty = InterfaceSettingsBody::default();

        assert!(unknown.to_settings().is_err());
        assert!(empty.to_settings().is_err());
    }

    #[test]
    fn settings_dto_reports_only_what_the_device_reports() {
        let reported = InterfaceSettings {
            fields: crate::protocol::admin::SETTING_LINK | crate::protocol::admin::SETTING_TXQUEUELEN,
            link_up: true,
            txqueuelen: 10,
            ..Default::default()
        };

        let dto = InterfaceSettingsDto::from(reported);

        assert_eq!(dto.up, Some(true));
        assert_eq!(dto.txqueuelen, Some(10));
        assert_eq!(dto.bitrate, None);
        assert!(dto.modes.is_empty());
    }
}
