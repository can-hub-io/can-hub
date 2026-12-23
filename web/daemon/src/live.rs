//! Reading one bus for a live view: an ordinary client session on the hub unix
//! socket, and the buffer between it and a browser that may be slower.

use std::io;
use std::sync::{Arc, Mutex, PoisonError};

use serde::Serialize;
use tokio::io::{AsyncReadExt, AsyncWriteExt, BufReader};
use tokio::net::UnixStream;
use tokio::sync::Semaphore;
use tokio::time::timeout;

use crate::hub_socket::HUB_IO_TIMEOUT;
use crate::protocol::admin::CanFilter;
use crate::protocol::frames::{self, Frame, FrameKind, OPEN_STATUS_OK};
use crate::protocol::{DecodeError, Header, MessageType, HEADER_SIZE};

/// The label the hub shows for these sessions among its clients.
const CLIENT_NAME: &str = "can-hub-web live view";

/// Live views open at once, all users together.
const VIEWS_MAX: usize = 32;

/// Frames one batch carries. At ten batches a second this passes a saturated
/// 1 Mbit/s bus, with room to spare for a late batch; whatever does not fit is
/// counted as lost.
const BATCH_FRAMES_MAX: usize = 2500;

pub fn view_permits() -> Arc<Semaphore> {
    Arc::new(Semaphore::new(VIEWS_MAX))
}

#[derive(Debug)]
pub enum LiveError {
    Io(io::Error),
    Decode(DecodeError),
    /// The hub refused the OPEN: the interface left between listing and opening.
    Refused(u8),
    /// The hub sent an ERROR, with its reason.
    Ended(String),
}

impl From<io::Error> for LiveError {
    fn from(error: io::Error) -> Self {
        LiveError::Io(error)
    }
}

impl From<DecodeError> for LiveError {
    fn from(error: DecodeError) -> Self {
        LiveError::Decode(error)
    }
}

/// An open bus. Dropping it closes the connection, and the hub its channel.
pub struct LiveSession {
    stream: BufReader<UnixStream>,
}

impl LiveSession {
    pub async fn open(socket_path: &str, interface_id: u32, filters: &[CanFilter]) -> Result<LiveSession, LiveError> {
        timeout(HUB_IO_TIMEOUT, Self::handshake(socket_path, interface_id, filters))
            .await
            .unwrap_or_else(|_| Err(LiveError::Io(io::ErrorKind::TimedOut.into())))
    }

    /// The next frame, waiting for as long as the bus stays silent.
    pub async fn next_frame(&mut self) -> Result<Frame, LiveError> {
        loop {
            let message = self.read_message().await?;
            if message[0] == MessageType::Frame as u8 {
                return Ok(frames::decode_frame(&message)?);
            }
        }
    }

    async fn handshake(socket_path: &str, interface_id: u32, filters: &[CanFilter]) -> Result<LiveSession, LiveError> {
        let mut session = LiveSession { stream: BufReader::new(UnixStream::connect(socket_path).await?) };
        session.stream.write_all(&frames::encode_client_hello(CLIENT_NAME)).await?;
        session.stream.write_all(&frames::encode_open(interface_id)).await?;
        let ack = frames::decode_open_ack(&session.read_until(MessageType::OpenAck).await?)?;
        if ack.status != OPEN_STATUS_OK {
            return Err(LiveError::Refused(ack.status));
        }
        if !filters.is_empty() {
            session.apply_filters(ack.channel, filters).await?;
        }
        Ok(session)
    }

    /// SUBSCRIBE has no acknowledgement. The hub answers in order, so the pong
    /// marks where the frames it had let through unfiltered end.
    async fn apply_filters(&mut self, channel: u8, filters: &[CanFilter]) -> Result<(), LiveError> {
        self.stream.write_all(&frames::encode_subscribe(channel, filters)).await?;
        self.stream.write_all(&frames::encode_ping()).await?;
        self.read_until(MessageType::Ping).await?;
        Ok(())
    }

    async fn read_until(&mut self, kind: MessageType) -> Result<Vec<u8>, LiveError> {
        loop {
            let message = self.read_message().await?;
            if message[0] == kind as u8 {
                return Ok(message);
            }
        }
    }

    async fn read_message(&mut self) -> Result<Vec<u8>, LiveError> {
        let mut message = vec![0u8; HEADER_SIZE];
        self.stream.read_exact(&mut message).await?;
        let header = Header::parse(&message)?;
        message.resize(HEADER_SIZE + usize::from(header.length), 0);
        self.stream.read_exact(&mut message[HEADER_SIZE..]).await?;
        if header.message_type == MessageType::Error as u8 {
            return Err(LiveError::Ended(frames::decode_error(&message)?));
        }
        Ok(message)
    }
}

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct LiveFrameDto {
    pub can_id: u32,
    pub extended: bool,
    pub kind: &'static str,
    pub timestamp_us: u64,
    pub length: u8,
    /// Payload in upper-case hex, two digits a byte.
    pub data: String,
}

impl From<Frame> for LiveFrameDto {
    fn from(frame: Frame) -> Self {
        LiveFrameDto {
            can_id: frame.can_id,
            extended: frame.extended,
            kind: match frame.kind {
                FrameKind::Classic => "classic",
                FrameKind::Fd => "fd",
                FrameKind::Remote => "remote",
                FrameKind::Error => "error",
            },
            timestamp_us: frame.timestamp_us,
            length: frame.length,
            data: frame.payload.iter().map(|byte| format!("{byte:02X}")).collect(),
        }
    }
}

/// One WebSocket message: the frames since the previous one, oldest first, and
/// how many more arrived after them and were left out.
#[derive(Debug, Default, Serialize)]
pub struct LiveBatch {
    pub frames: Vec<LiveFrameDto>,
    pub lost: u64,
}

/// Where the hub side leaves frames and the browser side collects them. When a
/// batch is full the newest frames are the ones left out, so a batch never has
/// a hole in the middle.
#[derive(Default)]
pub struct LiveBuffer {
    batch: Mutex<LiveBatch>,
}

impl LiveBuffer {
    pub fn push(&self, frame: Frame) {
        let mut batch = self.batch.lock().unwrap_or_else(PoisonError::into_inner);
        if batch.frames.len() < BATCH_FRAMES_MAX {
            batch.frames.push(frame.into());
        } else {
            batch.lost += 1;
        }
    }

    /// The pending batch, or None when nothing arrived.
    pub fn take(&self) -> Option<LiveBatch> {
        let mut batch = self.batch.lock().unwrap_or_else(PoisonError::into_inner);
        if batch.frames.is_empty() {
            return None;
        }
        Some(std::mem::take(&mut *batch))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::protocol::frames::encode_frame;
    use std::path::PathBuf;
    use tokio::net::UnixListener;

    const HELLO_SIZE: usize = 76;
    const OPEN_SIZE: usize = 12;
    const ONE_FILTER_SUBSCRIBE_SIZE: usize = 16;

    fn bind_hub(name: &str) -> (UnixListener, PathBuf) {
        let path = std::env::temp_dir().join(format!("canhub-live-{name}-{}.sock", std::process::id()));
        let _ = std::fs::remove_file(&path);
        (UnixListener::bind(&path).unwrap(), path)
    }

    fn message(kind: MessageType, payload: &[u8]) -> Vec<u8> {
        let mut out = vec![0u8; HEADER_SIZE];
        Header::write(&mut out, kind, 0, payload.len() as u16);
        out.extend_from_slice(payload);
        out
    }

    async fn accept_open(listener: UnixListener, status: u8) -> UnixStream {
        let (mut stream, _) = listener.accept().await.unwrap();
        stream.read_exact(&mut [0u8; HELLO_SIZE + OPEN_SIZE]).await.unwrap();
        stream.write_all(&message(MessageType::OpenAck, &[status, 5, 0, 0, 7, 0, 0, 0])).await.unwrap();
        stream
    }

    fn a_frame(can_id: u32) -> Frame {
        frames::decode_frame(&encode_frame(can_id, 1, 0, &[0xAB, 0x01])).unwrap()
    }

    #[tokio::test]
    async fn frames_come_out_in_the_order_the_hub_sent_them() {
        let (listener, path) = bind_hub("order");
        let hub = tokio::spawn(async move {
            let mut stream = accept_open(listener, 0).await;
            stream.write_all(&[encode_frame(0x10, 1, 0, &[1]), encode_frame(0x20, 2, 0, &[2])].concat()).await.unwrap();
        });

        let mut session = LiveSession::open(path.to_str().unwrap(), 7, &[]).await.unwrap();
        let ids = [session.next_frame().await.unwrap().can_id, session.next_frame().await.unwrap().can_id];

        assert_eq!(ids, [0x10, 0x20]);
        hub.await.unwrap();
    }

    #[tokio::test]
    async fn frames_sent_before_the_filter_took_effect_are_skipped() {
        let (listener, path) = bind_hub("filter");
        let hub = tokio::spawn(async move {
            let mut stream = accept_open(listener, 0).await;
            stream.write_all(&encode_frame(0x999, 1, 0, &[])).await.unwrap();
            stream.read_exact(&mut [0u8; ONE_FILTER_SUBSCRIBE_SIZE + HEADER_SIZE]).await.unwrap();
            stream.write_all(&message(MessageType::Ping, &[])).await.unwrap();
            stream.write_all(&encode_frame(0x100, 2, 0, &[])).await.unwrap();
        });

        let filters = [CanFilter { can_id: 0x100, can_mask: 0x7FF }];
        let mut session = LiveSession::open(path.to_str().unwrap(), 7, &filters).await.unwrap();

        assert_eq!(session.next_frame().await.unwrap().can_id, 0x100);
        hub.await.unwrap();
    }

    #[tokio::test]
    async fn a_refused_open_reports_its_status() {
        let (listener, path) = bind_hub("refused");
        let hub = tokio::spawn(async move { accept_open(listener, 1).await });

        let opened = LiveSession::open(path.to_str().unwrap(), 7, &[]).await;

        assert!(matches!(opened, Err(LiveError::Refused(1))));
        hub.await.unwrap();
    }

    #[tokio::test]
    async fn a_hub_that_never_answers_times_out() {
        let (_listener, path) = bind_hub("silent");

        let opened = LiveSession::open(path.to_str().unwrap(), 7, &[]).await;

        assert!(matches!(opened, Err(LiveError::Io(error)) if error.kind() == io::ErrorKind::TimedOut));
    }

    #[test]
    fn a_batch_hands_over_what_arrived_since_the_previous_one() {
        let buffer = LiveBuffer::default();
        buffer.push(a_frame(0x10));

        let batch = buffer.take().unwrap();

        assert_eq!((batch.frames[0].can_id, batch.frames[0].data.as_str()), (0x10, "AB01"));
        assert!(buffer.take().is_none());
    }

    #[test]
    fn a_full_batch_counts_the_newest_frames_as_lost() {
        let buffer = LiveBuffer::default();
        for can_id in 0..BATCH_FRAMES_MAX as u32 + 3 {
            buffer.push(a_frame(can_id));
        }

        let batch = buffer.take().unwrap();

        assert_eq!((batch.frames.len(), batch.lost), (BATCH_FRAMES_MAX, 3));
        assert_eq!(batch.frames[0].can_id, 0);
    }
}
