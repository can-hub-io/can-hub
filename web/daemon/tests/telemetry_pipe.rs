//! End-to-end telemetry pipe: a mock hub on a unix socket answers the admin
//! samples, `telemetry::run` polls it, and a broadcast subscriber receives a
//! frame with non-zero rates. Exercises the admin client, the poll loop and
//! the rate arithmetic over a real socket (the WebSocket forwarding on top is
//! a thin broadcast→send and is covered by the unit tests).

use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::time::Duration;

use can_hub_web::hub_socket::HubSessions;
use can_hub_web::telemetry::{self, TelemetryFrame};
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::UnixListener;
use tokio::sync::broadcast::Receiver;

const HELLO_SIZE: usize = 76;
const HEADER_SIZE: usize = 4;
const ADMIN_STATUS: u8 = 0x10;
const ADMIN_INTERFACES: u8 = 0x20;
const ADMIN_TXNS: u8 = 0x3C;

fn status_reply(received: u64) -> Vec<u8> {
    let mut buffer = vec![0u8; 48];
    buffer[0] = 0x11; // ADMIN_STATUS_REPLY
    buffer[2..4].copy_from_slice(&44u16.to_le_bytes());
    buffer[4..6].copy_from_slice(&1u16.to_le_bytes()); // peer_count
    buffer[16..24].copy_from_slice(&received.to_le_bytes()); // frames_received
    buffer
}

fn interfaces_reply(frames_received: u64) -> Vec<u8> {
    let mut buffer = vec![0u8; 8 + 168];
    buffer[0] = 0x21; // ADMIN_INTERFACES_REPLY
    buffer[2..4].copy_from_slice(&172u16.to_le_bytes());
    buffer[4] = 1; // count
    let base = 8;
    buffer[base..base + 4].copy_from_slice(&1u32.to_le_bytes()); // interface_id
    buffer[base + 8..base + 16].copy_from_slice(&frames_received.to_le_bytes());
    let name = b"truck42";
    buffer[base + 16..base + 16 + name.len()].copy_from_slice(name);
    let iface = b"can0";
    buffer[base + 144..base + 144 + iface.len()].copy_from_slice(iface);
    buffer
}

fn txns_reply() -> Vec<u8> {
    let mut buffer = vec![0u8; 8];
    buffer[0] = 0x3D; // ADMIN_TXNS_REPLY, no transaction in flight
    buffer[2..4].copy_from_slice(&4u16.to_le_bytes());
    buffer
}

/// Serve the poll loop's session: read HELLO, then answer each request by type.
/// Every status request reports 100 frames more than the one before it, so the
/// loop sees a positive rate.
async fn serve_session(listener: UnixListener) {
    let (mut stream, _) = listener.accept().await.unwrap();
    let mut hello = [0u8; HELLO_SIZE];
    stream.read_exact(&mut hello).await.unwrap();

    let mut received = 900;
    loop {
        let mut header = [0u8; HEADER_SIZE];
        if stream.read_exact(&mut header).await.is_err() {
            return;
        }
        let mut payload = vec![0u8; u16::from_le_bytes([header[2], header[3]]) as usize];
        if stream.read_exact(&mut payload).await.is_err() {
            return;
        }
        if header[0] == ADMIN_STATUS {
            received += 100;
        }
        let reply = match header[0] {
            ADMIN_STATUS => status_reply(received),
            ADMIN_INTERFACES => interfaces_reply(received),
            ADMIN_TXNS => txns_reply(),
            other => panic!("unexpected admin request type {other:#x}"),
        };
        if stream.write_all(&reply).await.is_err() {
            return;
        }
    }
}

fn bind_hub(name: &str) -> (UnixListener, PathBuf) {
    let path = std::env::temp_dir().join(format!("canhub-{name}-{}.sock", std::process::id()));
    let _ = std::fs::remove_file(&path);
    (UnixListener::bind(&path).unwrap(), path)
}

fn sessions_to(path: &Path) -> Arc<HubSessions> {
    Arc::new(HubSessions::new(path.to_str().unwrap()))
}

async fn next_frame(receiver: &mut Receiver<Arc<TelemetryFrame>>) -> Arc<TelemetryFrame> {
    tokio::time::timeout(Duration::from_secs(5), receiver.recv())
        .await
        .expect("a telemetry frame within 5s")
        .expect("broadcast delivered")
}

#[tokio::test]
async fn poll_loop_broadcasts_rates() {
    let (listener, path) = bind_hub("telemetry-rates");
    let server = tokio::spawn(serve_session(listener));
    let sender = telemetry::channel();
    let mut receiver = sender.subscribe();
    let poller = tokio::spawn(telemetry::run(sessions_to(&path), sender, Duration::from_millis(100)));

    let frame = next_frame(&mut receiver).await;

    assert_eq!(frame.received, 1100);
    assert!(frame.rates.received_per_s > 0.0, "expected positive rate, got {}", frame.rates.received_per_s);
    assert_eq!(frame.interfaces.len(), 1);
    assert_eq!(frame.interfaces[0].interface_name, "can0");
    assert!(frame.interfaces[0].frames_per_s > 0.0);
    assert_eq!(frame.transactions.active, 0);
    assert!(frame.transactions_in_flight.is_empty());

    poller.abort();
    server.abort();
    let _ = std::fs::remove_file(&path);
}

#[tokio::test]
async fn polling_starts_with_the_first_subscriber() {
    let (listener, path) = bind_hub("telemetry-idle");
    let sender = telemetry::channel();
    let poller = tokio::spawn(telemetry::run(sessions_to(&path), sender.clone(), Duration::from_millis(10)));

    let connected_unwatched = tokio::time::timeout(Duration::from_millis(200), listener.accept()).await.is_ok();
    let server = tokio::spawn(serve_session(listener));
    let mut receiver = sender.subscribe();
    let frame = next_frame(&mut receiver).await;

    assert!(!connected_unwatched);
    assert_eq!(frame.received, 1100);

    poller.abort();
    server.abort();
    let _ = std::fs::remove_file(&path);
}
