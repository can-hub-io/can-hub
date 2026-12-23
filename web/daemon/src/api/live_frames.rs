//! The live view of one bus: the buses to choose from and the WebSocket that
//! carries their frames, both behind `frames.read`.

use std::sync::Arc;
use std::time::Duration;

use axum::extract::ws::{close_code, CloseFrame, Message, WebSocket, WebSocketUpgrade};
use axum::extract::{Query, State};
use axum::http::HeaderMap;
use axum::response::Response;
use axum::Json;
use serde::Deserialize;
use tokio::time::{interval, timeout, MissedTickBehavior};

use crate::auth::Permission;
use crate::live::{LiveBuffer, LiveError, LiveSession};
use crate::protocol::admin::{CanFilter, InterfaceEntry};
use crate::protocol::frames::SUBSCRIBE_FILTERS_MAX;

use super::dtos::BridgeEndpointDto;
use super::error::ApiError;
use super::middleware::{cookie_value, SESSION_COOKIE};
use super::names;
use super::{with_admin, with_auth, AppState};

const BATCH_INTERVAL: Duration = Duration::from_millis(100);
const ACCESS_RECHECK: Duration = Duration::from_secs(1);
/// A browser that takes nothing for this long is gone.
const SEND_TIMEOUT: Duration = Duration::from_secs(10);

/// WebSocket close codes of the application range; the reason goes with them.
const CLOSE_BUS_OFFLINE: u16 = 4404;
const CLOSE_TOO_MANY_VIEWS: u16 = 4429;
const CLOSE_HUB_LOST: u16 = 4502;

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
pub(crate) struct LiveQuery {
    agent_name: String,
    interface_name: String,
    /// `id:mask` pairs in hex, comma separated; empty for every id.
    #[serde(default)]
    filters: String,
}

struct Ending {
    code: u16,
    reason: String,
}

pub(crate) async fn buses(State(state): State<AppState>) -> Result<Json<Vec<BridgeEndpointDto>>, ApiError> {
    let entries = with_admin(&state, |client| client.interfaces()).await?;
    let names = entries
        .into_iter()
        .map(|entry| BridgeEndpointDto { agent_name: entry.agent_name, interface_name: entry.interface_name });
    Ok(Json(names.collect()))
}

pub(crate) async fn frames_ws(
    State(state): State<AppState>,
    Query(query): Query<LiveQuery>,
    headers: HeaderMap,
    ws: WebSocketUpgrade,
) -> Result<Response, ApiError> {
    names::bus(&query.agent_name, &query.interface_name)?;
    let filters = parse_filters(&query.filters)?;
    let token = cookie_value(&headers, SESSION_COOKIE).unwrap_or_default();
    Ok(ws.on_upgrade(move |socket| serve_view(socket, state, query, filters, token)))
}

async fn serve_view(mut socket: WebSocket, state: AppState, query: LiveQuery, filters: Vec<CanFilter>, token: String) {
    let ending = watch(&mut socket, &state, &query, &filters, &token).await;
    if let Some(Ending { code, reason }) = ending {
        let frame = CloseFrame { code, reason: reason.into() };
        let _ = timeout(SEND_TIMEOUT, socket.send(Message::Close(Some(frame)))).await;
    }
}

/// Pump the bus into the socket until either side ends. None when the browser
/// is the one that left.
async fn watch(
    socket: &mut WebSocket,
    state: &AppState,
    query: &LiveQuery,
    filters: &[CanFilter],
    token: &str,
) -> Option<Ending> {
    let Ok(_permit) = Arc::clone(&state.live_views).try_acquire_owned() else {
        return Some(Ending { code: CLOSE_TOO_MANY_VIEWS, reason: "too many live views open".into() });
    };
    let session = match open_bus(state, query, filters).await {
        Ok(session) => session,
        Err(ending) => return Some(ending),
    };

    let buffer = LiveBuffer::default();
    tokio::select! {
        error = fill(session, &buffer) => Some(ending_of(error)),
        ending = drain(socket, state, &buffer, token) => ending,
    }
}

async fn open_bus(state: &AppState, query: &LiveQuery, filters: &[CanFilter]) -> Result<LiveSession, Ending> {
    let interfaces = with_admin(state, |client| client.interfaces()).await.map_err(|_| hub_lost())?;
    let interface_id = interface_named(&interfaces, query).ok_or_else(bus_offline)?;
    LiveSession::open(state.hub.socket_path(), interface_id, filters).await.map_err(ending_of)
}

async fn fill(mut session: LiveSession, buffer: &LiveBuffer) -> LiveError {
    loop {
        match session.next_frame().await {
            Ok(frame) => buffer.push(frame),
            Err(error) => return error,
        }
    }
}

async fn drain(socket: &mut WebSocket, state: &AppState, buffer: &LiveBuffer, token: &str) -> Option<Ending> {
    let mut batches = interval(BATCH_INTERVAL);
    let mut recheck = interval(ACCESS_RECHECK);
    batches.set_missed_tick_behavior(MissedTickBehavior::Delay);
    loop {
        tokio::select! {
            _ = batches.tick() => {
                let Some(batch) = buffer.take() else { continue };
                let Ok(json) = serde_json::to_string(&batch) else { continue };
                let sent = timeout(SEND_TIMEOUT, socket.send(Message::Text(json.into()))).await;
                if !matches!(sent, Ok(Ok(()))) {
                    return None;
                }
            }
            received = socket.recv() => {
                if !matches!(received, Some(Ok(message)) if !matches!(message, Message::Close(_))) {
                    return None;
                }
            }
            _ = recheck.tick() => {
                if !may_read_frames(state, token).await {
                    return Some(Ending { code: close_code::POLICY, reason: "session ended".into() });
                }
            }
        }
    }
}

async fn may_read_frames(state: &AppState, token: &str) -> bool {
    let token = token.to_string();
    let allowed = with_auth(state, move |store| {
        let Some(session) = store.validate_session(&token)? else { return Ok(false) };
        Ok(store.effective_permissions(session.user_id)?.contains(&Permission::FramesRead))
    });
    matches!(allowed.await, Ok(true))
}

fn interface_named(interfaces: &[InterfaceEntry], query: &LiveQuery) -> Option<u32> {
    interfaces
        .iter()
        .find(|entry| entry.agent_name == query.agent_name && entry.interface_name == query.interface_name)
        .map(|entry| entry.interface_id)
}

fn ending_of(error: LiveError) -> Ending {
    match error {
        LiveError::Refused(_) => bus_offline(),
        LiveError::Ended(reason) => Ending { code: CLOSE_HUB_LOST, reason },
        LiveError::Io(_) | LiveError::Decode(_) => hub_lost(),
    }
}

fn bus_offline() -> Ending {
    Ending { code: CLOSE_BUS_OFFLINE, reason: "the bus is not connected".into() }
}

fn hub_lost() -> Ending {
    Ending { code: CLOSE_HUB_LOST, reason: "the hub is not responding".into() }
}

fn parse_filters(text: &str) -> Result<Vec<CanFilter>, ApiError> {
    let filters: Option<Vec<CanFilter>> = text.split(',').filter(|pair| !pair.is_empty()).map(parse_filter).collect();
    let filters = filters.ok_or_else(|| ApiError::BadRequest("filters are id:mask pairs in hex".into()))?;
    if filters.len() > SUBSCRIBE_FILTERS_MAX {
        return Err(ApiError::BadRequest(format!("at most {SUBSCRIBE_FILTERS_MAX} filters")));
    }
    Ok(filters)
}

fn parse_filter(pair: &str) -> Option<CanFilter> {
    let (id, mask) = pair.split_once(':')?;
    Some(CanFilter { can_id: u32::from_str_radix(id, 16).ok()?, can_mask: u32::from_str_radix(mask, 16).ok()? })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn filters_are_hex_pairs_separated_by_commas() {
        let filters = parse_filters("100:7ff,18DAF110:1fffffff").ok().unwrap();

        assert_eq!(filters[0], CanFilter { can_id: 0x100, can_mask: 0x7FF });
        assert_eq!(filters[1], CanFilter { can_id: 0x18DA_F110, can_mask: 0x1FFF_FFFF });
    }

    #[test]
    fn no_filters_means_every_id() {
        assert!(parse_filters("").ok().unwrap().is_empty());
    }

    #[test]
    fn a_filter_without_a_mask_is_refused() {
        assert!(matches!(parse_filters("100"), Err(ApiError::BadRequest(_))));
    }

    #[test]
    fn more_filters_than_the_wire_carries_are_refused() {
        let filters = vec!["1:7ff"; SUBSCRIBE_FILTERS_MAX + 1].join(",");

        assert!(matches!(parse_filters(&filters), Err(ApiError::BadRequest(_))));
    }
}
