//! Connecting the synchronous admin client to the hub unix socket with a bound
//! read/write timeout, so a wedged hub cannot strand the blocking task that
//! drives a request (or the telemetry poll loop) forever, and keeping those
//! sessions open between requests.

use std::io::{ErrorKind, Read};
use std::os::unix::net::UnixStream;
use std::sync::{Mutex, MutexGuard, PoisonError};
use std::time::Duration;

use crate::admin_client::{AdminClient, AdminClientError};

/// How long a single admin read or write may block before it fails. A healthy
/// hub answers in microseconds; this only bounds a hung one.
pub const HUB_IO_TIMEOUT: Duration = Duration::from_secs(2);

/// Connect to the hub admin socket, arm the I/O timeout, and complete the admin
/// HELLO handshake.
pub fn connect(socket_path: &str) -> Result<AdminClient<UnixStream>, AdminClientError> {
    let stream = UnixStream::connect(socket_path)?;
    stream.set_read_timeout(Some(HUB_IO_TIMEOUT))?;
    stream.set_write_timeout(Some(HUB_IO_TIMEOUT))?;
    AdminClient::connect(stream)
}

/// Sessions kept open while nobody uses them. Requests beyond it still run at
/// once, each over a session closed afterwards.
const MAX_IDLE_SESSIONS: usize = 4;

/// The admin sessions the REST handlers and the telemetry loop share. Each
/// query has a session to itself, so one waiting on a slow agent holds up
/// nobody else.
pub struct HubSessions {
    socket_path: String,
    idle: Mutex<Vec<AdminClient<UnixStream>>>,
}

impl HubSessions {
    pub fn new(socket_path: impl Into<String>) -> Self {
        HubSessions { socket_path: socket_path.into(), idle: Mutex::new(Vec::new()) }
    }

    pub fn socket_path(&self) -> &str {
        &self.socket_path
    }

    /// Run `query` over an open session, connecting when none is idle. A
    /// session whose query failed is closed: a late reply would answer the
    /// next request. The query is never retried, it may have reached the hub.
    pub fn run<T>(
        &self,
        query: impl FnOnce(&mut AdminClient<UnixStream>) -> Result<T, AdminClientError>,
    ) -> Result<T, AdminClientError> {
        let mut client = match self.take_idle() {
            Some(client) => client,
            None => connect(&self.socket_path)?,
        };
        let value = query(&mut client)?;
        self.keep(client);
        Ok(value)
    }

    fn take_idle(&self) -> Option<AdminClient<UnixStream>> {
        let mut idle = self.lock_idle();
        while let Some(client) = idle.pop() {
            if is_quiet(client.transport()) {
                return Some(client);
            }
        }
        None
    }

    fn keep(&self, client: AdminClient<UnixStream>) {
        let mut idle = self.lock_idle();
        if idle.len() < MAX_IDLE_SESSIONS {
            idle.push(client);
        }
    }

    fn lock_idle(&self) -> MutexGuard<'_, Vec<AdminClient<UnixStream>>> {
        self.idle.lock().unwrap_or_else(PoisonError::into_inner)
    }
}

/// The hub sends nothing unasked to an idle session, so anything readable is
/// its close or an error: either way the session is spent.
fn is_quiet(mut stream: &UnixStream) -> bool {
    if stream.set_nonblocking(true).is_err() {
        return false;
    }
    let outcome = stream.read(&mut [0u8; 1]);
    let quiet = matches!(outcome, Err(error) if error.kind() == ErrorKind::WouldBlock);
    quiet && stream.set_nonblocking(false).is_ok()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::protocol::{Header, MessageType, HEADER_SIZE};
    use std::io::Write;
    use std::os::unix::net::UnixListener;
    use std::path::PathBuf;
    use std::thread;
    use std::time::Instant;

    #[test]
    fn wedged_hub_times_out() {
        let dir = std::env::temp_dir().join(format!("canhub-hubsock-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join("hub.sock");
        let _ = std::fs::remove_file(&path);
        let listener = UnixListener::bind(&path).unwrap();

        // A hub that accepts the connection and then never answers.
        let accepted = thread::spawn(move || {
            let (mut stream, _) = listener.accept().unwrap();
            let mut sink = [0u8; 64];
            let _ = stream.read(&mut sink);
            thread::sleep(Duration::from_secs(10));
        });

        let path_string = path.to_str().unwrap().to_string();
        let started = Instant::now();
        let mut client = connect(&path_string).unwrap();
        let outcome = client.status();
        assert!(matches!(outcome, Err(AdminClientError::Io(_))));
        assert!(started.elapsed() < HUB_IO_TIMEOUT * 3, "should fail near the timeout, not hang");

        drop(accepted);
        let _ = std::fs::remove_file(&path);
    }

    const HELLO_SIZE: usize = 76;

    fn bind_hub(name: &str) -> (UnixListener, PathBuf) {
        let path = std::env::temp_dir().join(format!("canhub-{name}-{}.sock", std::process::id()));
        let _ = std::fs::remove_file(&path);
        (UnixListener::bind(&path).unwrap(), path)
    }

    fn sessions_to(path: &std::path::Path) -> HubSessions {
        HubSessions::new(path.to_str().unwrap())
    }

    /// Answer `requests` status requests on the next connection, reporting
    /// `peer_count` so a test can tell which session served it, then close it.
    fn serve_session(listener: &UnixListener, peer_count: u16, requests: usize) {
        let (mut stream, _) = listener.accept().unwrap();
        stream.read_exact(&mut [0u8; HELLO_SIZE]).unwrap();
        for _ in 0..requests {
            stream.read_exact(&mut [0u8; HEADER_SIZE]).unwrap();
            stream.write_all(&status_reply(peer_count)).unwrap();
        }
    }

    fn status_reply(peer_count: u16) -> Vec<u8> {
        let mut buffer = vec![0u8; 48];
        Header::write(&mut buffer, MessageType::AdminStatusReply, 0, 44);
        buffer[4..6].copy_from_slice(&peer_count.to_le_bytes());
        buffer
    }

    fn peer_count(sessions: &HubSessions) -> u16 {
        sessions.run(|client| client.status()).unwrap().peer_count
    }

    #[test]
    fn successive_queries_share_a_session() {
        let (listener, path) = bind_hub("shared");
        let hub = thread::spawn(move || serve_session(&listener, 1, 3));
        let sessions = sessions_to(&path);

        let served_by = [peer_count(&sessions), peer_count(&sessions), peer_count(&sessions)];

        assert_eq!(served_by, [1, 1, 1]);
        hub.join().unwrap();
        let _ = std::fs::remove_file(&path);
    }

    #[test]
    fn a_session_the_hub_closed_is_replaced() {
        let (listener, path) = bind_hub("replaced");
        let sessions = sessions_to(&path);
        let (closed, wait_closed) = std::sync::mpsc::channel();
        let hub = thread::spawn(move || {
            serve_session(&listener, 1, 1);
            closed.send(()).unwrap();
            serve_session(&listener, 2, 1);
        });

        let before = peer_count(&sessions);
        wait_closed.recv().unwrap();
        let after = peer_count(&sessions);

        assert_eq!((before, after), (1, 2));
        hub.join().unwrap();
        let _ = std::fs::remove_file(&path);
    }

    #[test]
    fn a_failed_query_closes_its_session() {
        let (listener, path) = bind_hub("failed");
        let sessions = sessions_to(&path);
        let hub = thread::spawn(move || {
            serve_session(&listener, 1, 1);
            serve_session(&listener, 2, 1);
        });

        let failed = sessions.run(|client| {
            client.status()?;
            Err::<(), _>(AdminClientError::TooManyPages)
        });
        let after = peer_count(&sessions);

        assert!(failed.is_err());
        assert_eq!(after, 2);
        hub.join().unwrap();
        let _ = std::fs::remove_file(&path);
    }

    #[test]
    fn a_query_in_progress_does_not_hold_up_another() {
        let (listener, path) = bind_hub("parallel");
        let sessions = sessions_to(&path);
        let hub = thread::spawn(move || {
            let (_waiting, _) = listener.accept().unwrap();
            serve_session(&listener, 2, 1);
        });

        let other = sessions.run(|_waiting| Ok(peer_count(&sessions))).unwrap();

        assert_eq!(other, 2);
        hub.join().unwrap();
        let _ = std::fs::remove_file(&path);
    }
}
