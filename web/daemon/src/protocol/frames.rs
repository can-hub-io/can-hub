//! Data plane, client side: the messages that open one interface, filter it and
//! carry its frames. The daemon only reads a bus, so FRAME is decoded and never
//! encoded.

use super::admin::CanFilter;
use super::{read_u32, read_u64, write_fixed_str, DecodeError, Header, MessageType, Role, HEADER_SIZE, HELLO_SIZE};

const HELLO_NAME_OFFSET: usize = 12;
const HELLO_NAME_SIZE: usize = 64;
const OPEN_SIZE: usize = 12;
const OPEN_FLAG_ERROR_FRAMES: u8 = 0x08;
const OPEN_ACK_SIZE: usize = 12;
const SUBSCRIBE_FIXED_SIZE: usize = 8;
const FILTER_SIZE: usize = 8;
const FRAME_FIXED_SIZE: usize = 20;
const ERROR_SIZE: usize = 72;
const ERROR_DETAIL_OFFSET: usize = 8;
const ERROR_DETAIL_SIZE: usize = 64;

const CAN_ID_MASK: u32 = 0x1FFF_FFFF;
const CAN_FLAG_ERROR: u32 = 1 << 29;
const CAN_FLAG_REMOTE: u32 = 1 << 30;
const CAN_FLAG_EXTENDED: u32 = 1 << 31;
const FRAME_FLAG_FD: u8 = 0x01;

/// SUBSCRIBE carries at most this many filters.
pub const SUBSCRIBE_FILTERS_MAX: usize = 16;
pub const OPEN_STATUS_OK: u8 = 0;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FrameKind {
    Classic,
    Fd,
    Remote,
    Error,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Frame {
    pub can_id: u32,
    pub extended: bool,
    pub kind: FrameKind,
    pub timestamp_us: u64,
    pub length: u8,
    pub payload: Vec<u8>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct OpenAck {
    pub status: u8,
    pub channel: u8,
}

pub fn encode_client_hello(name: &str) -> [u8; HELLO_SIZE] {
    let mut out = super::encode_hello(Role::Client, 0, 0);
    write_fixed_str(&mut out, HELLO_NAME_OFFSET, HELLO_NAME_SIZE, name);
    out
}

/// OPEN for reading, bus error frames included.
pub fn encode_open(interface_id: u32) -> [u8; OPEN_SIZE] {
    let mut out = [0u8; OPEN_SIZE];
    Header::write(&mut out, MessageType::Open, 0, (OPEN_SIZE - HEADER_SIZE) as u16);
    out[4..8].copy_from_slice(&interface_id.to_le_bytes());
    out[8] = OPEN_FLAG_ERROR_FRAMES;
    out
}

pub fn decode_open_ack(buffer: &[u8]) -> Result<OpenAck, DecodeError> {
    expect(buffer, MessageType::OpenAck, OPEN_ACK_SIZE)?;
    Ok(OpenAck { status: buffer[4], channel: buffer[5] })
}

/// The caller keeps `filters` within SUBSCRIBE_FILTERS_MAX.
pub fn encode_subscribe(channel: u8, filters: &[CanFilter]) -> Vec<u8> {
    let mut out = vec![0u8; SUBSCRIBE_FIXED_SIZE];
    out[4] = channel;
    out[5] = filters.len() as u8;
    for filter in filters {
        out.extend_from_slice(&filter.can_id.to_le_bytes());
        out.extend_from_slice(&filter.can_mask.to_le_bytes());
    }
    let payload_len = (SUBSCRIBE_FIXED_SIZE - HEADER_SIZE + filters.len() * FILTER_SIZE) as u16;
    Header::write(&mut out, MessageType::Subscribe, 0, payload_len);
    out
}

pub fn encode_ping() -> [u8; HEADER_SIZE] {
    let mut out = [0u8; HEADER_SIZE];
    Header::write(&mut out, MessageType::Ping, 0, 0);
    out
}

pub fn decode_frame(buffer: &[u8]) -> Result<Frame, DecodeError> {
    expect(buffer, MessageType::Frame, FRAME_FIXED_SIZE)?;
    let raw_id = read_u32(buffer, 4);
    let length = buffer[17];
    let end = FRAME_FIXED_SIZE + usize::from(length);
    if buffer.len() < end {
        return Err(DecodeError::TruncatedEntries);
    }
    Ok(Frame {
        can_id: raw_id & CAN_ID_MASK,
        extended: raw_id & CAN_FLAG_EXTENDED != 0,
        kind: kind_of(raw_id, buffer[18]),
        timestamp_us: read_u64(buffer, 8),
        length,
        payload: buffer[FRAME_FIXED_SIZE..end].to_vec(),
    })
}

/// The detail text of an ERROR.
pub fn decode_error(buffer: &[u8]) -> Result<String, DecodeError> {
    expect(buffer, MessageType::Error, ERROR_SIZE)?;
    Ok(super::read_fixed_str(buffer, ERROR_DETAIL_OFFSET, ERROR_DETAIL_SIZE))
}

fn kind_of(raw_id: u32, frame_flags: u8) -> FrameKind {
    if raw_id & CAN_FLAG_ERROR != 0 {
        FrameKind::Error
    } else if raw_id & CAN_FLAG_REMOTE != 0 {
        FrameKind::Remote
    } else if frame_flags & FRAME_FLAG_FD != 0 {
        FrameKind::Fd
    } else {
        FrameKind::Classic
    }
}

fn expect(buffer: &[u8], kind: MessageType, size: usize) -> Result<(), DecodeError> {
    let header = Header::parse(buffer)?;
    if header.message_type != kind as u8 {
        return Err(DecodeError::UnexpectedType { expected: kind as u8, got: header.message_type });
    }
    if buffer.len() < size {
        return Err(DecodeError::TooShort { need: size, got: buffer.len() });
    }
    Ok(())
}

#[cfg(test)]
pub(crate) fn encode_frame(raw_id: u32, timestamp_us: u64, frame_flags: u8, payload: &[u8]) -> Vec<u8> {
    let mut out = vec![0u8; FRAME_FIXED_SIZE];
    Header::write(&mut out, MessageType::Frame, 0, (FRAME_FIXED_SIZE - HEADER_SIZE + payload.len()) as u16);
    out[4..8].copy_from_slice(&raw_id.to_le_bytes());
    out[8..16].copy_from_slice(&timestamp_us.to_le_bytes());
    out[17] = payload.len() as u8;
    out[18] = frame_flags;
    out.extend_from_slice(payload);
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_client_hello_carries_its_role_and_name() {
        let hello = encode_client_hello("web");

        assert_eq!(hello[5], Role::Client as u8);
        assert_eq!(&hello[12..16], b"web\0");
    }

    #[test]
    fn an_open_asks_for_error_frames_and_not_for_write() {
        let open = encode_open(0x0102_0304);

        assert_eq!(open, [0x06, 0, 8, 0, 4, 3, 2, 1, 0x08, 0, 0, 0]);
    }

    #[test]
    fn a_subscribe_lists_its_filters_after_the_fixed_part() {
        let subscribe = encode_subscribe(3, &[CanFilter { can_id: 0x100, can_mask: 0x7FF }]);

        assert_eq!(subscribe, [0x08, 0, 12, 0, 3, 1, 0, 0, 0x00, 0x01, 0, 0, 0xFF, 0x07, 0, 0]);
    }

    #[test]
    fn a_frame_keeps_its_id_time_and_payload() {
        let frame = decode_frame(&encode_frame(0x123, 1_700_000_000_000_001, 0, &[0xDE, 0xAD])).unwrap();

        assert_eq!(frame.can_id, 0x123);
        assert_eq!(frame.timestamp_us, 1_700_000_000_000_001);
        assert_eq!((frame.length, frame.payload), (2, vec![0xDE, 0xAD]));
        assert_eq!((frame.kind, frame.extended), (FrameKind::Classic, false));
    }

    #[test]
    fn the_id_flags_and_the_fd_flag_name_the_kind() {
        let kind = |raw_id, flags| decode_frame(&encode_frame(raw_id, 0, flags, &[])).unwrap().kind;

        assert_eq!(kind(0x10, FRAME_FLAG_FD), FrameKind::Fd);
        assert_eq!(kind(CAN_FLAG_REMOTE | 0x10, 0), FrameKind::Remote);
        assert_eq!(kind(CAN_FLAG_ERROR | 0x10, 0), FrameKind::Error);
    }

    #[test]
    fn an_extended_id_loses_its_flag_bit() {
        let frame = decode_frame(&encode_frame(CAN_FLAG_EXTENDED | 0x18DA_F110, 0, 0, &[])).unwrap();

        assert_eq!((frame.can_id, frame.extended), (0x18DA_F110, true));
    }

    #[test]
    fn a_payload_length_past_the_end_is_refused() {
        let mut encoded = encode_frame(0x123, 0, 0, &[1, 2]);
        encoded[17] = 8;

        assert_eq!(decode_frame(&encoded), Err(DecodeError::TruncatedEntries));
    }
}
