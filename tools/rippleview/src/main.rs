//! Started by the QEMU launcher. The parent pipe owns the listener's lifetime.
//! The only client is Ripple, via QEMU's user-network gateway.
mod protocol;
mod webview;

use anyhow::{ensure, Result};
use protocol::{Request, MAX_METADATA, MAX_REQUEST};
use std::{
    io::{self, Read, Write},
    net::{Ipv4Addr, TcpListener, TcpStream},
    path::Path,
    sync::atomic::Ordering,
    thread,
    time::{Duration, Instant},
};
use webview::{pump, Apartment, View, STOP};

fn read_request(stream: &mut TcpStream, first: bool) -> Result<Option<Request>> {
    let mut header = [0u8; 4];
    // Continue dispatching COM callbacks while the tab is idle.
    stream.set_read_timeout(Some(Duration::from_millis(25)))?;
    loop {
        pump()?;
        match stream.read(&mut header[..1]) {
            Ok(0) => return Ok(None),
            Ok(_) => break,
            Err(e)
                if matches!(
                    e.kind(),
                    io::ErrorKind::TimedOut | io::ErrorKind::WouldBlock
                ) => {}
            Err(e) => return Err(e.into()),
        }
    }
    stream.set_read_timeout(Some(Duration::from_secs(3)))?;
    stream.read_exact(&mut header[1..])?;
    let len = u32::from_le_bytes(header) as usize;
    ensure!((1..=MAX_REQUEST).contains(&len));
    let mut json = vec![0; len];
    stream.read_exact(&mut json)?;
    let request: Request = serde_json::from_slice(&json)?;
    request.validate(first)?;
    Ok(Some(request))
}

fn reply(stream: &mut TcpStream, meta: &[u8], frame: &[u8]) -> Result<()> {
    ensure!(!meta.is_empty() && meta.len() <= MAX_METADATA && frame.len() <= protocol::MAX_PICTURE);
    let mut data = Vec::with_capacity(8 + meta.len() + frame.len());
    data.extend_from_slice(&(meta.len() as u32).to_le_bytes());
    data.extend_from_slice(&(frame.len() as u32).to_le_bytes());
    data.extend_from_slice(meta);
    data.extend_from_slice(frame);
    stream.write_all(&data)?;
    Ok(())
}

fn serve(mut stream: TcpStream, key: [u8; 36], folder: &Path) -> Result<()> {
    // On Windows accepted sockets can inherit non-blocking mode from the
    // listener. The greeting and length-prefixed messages use read_exact:
    // wait for the rest of a split packet up to the configured timeout.
    stream.set_nonblocking(false)?;
    stream.set_read_timeout(Some(Duration::from_secs(3)))?;
    stream.set_write_timeout(Some(Duration::from_secs(4)))?;
    stream.set_nodelay(true)?;
    let mut greeting = [0; 36];
    stream.read_exact(&mut greeting)?;
    ensure!(greeting == key, "invalid greeting");
    let _apartment = Apartment::open()?;
    let mut view: Option<View> = None;
    while let Some(request) = read_request(&mut stream, view.is_none())? {
        if view.is_none() {
            match View::new(folder, &request) {
                Ok(tab) => view = Some(tab),
                Err(e) => {
                    reply(&mut stream, br#"{"error":"runtime"}"#, &[])?;
                    return Err(e);
                }
            }
        }
        match view.as_mut().unwrap().exchange(&request) {
            Ok((meta, frame)) => reply(&mut stream, &meta, frame)?,
            Err(e) => {
                reply(&mut stream, br#"{"error":"page"}"#, &[])?;
                return Err(e);
            }
        }
    }
    Ok(())
}

fn main() -> Result<()> {
    let mut key = [0; 36];
    key[..4].copy_from_slice(b"RPV1");
    io::stdin().read_exact(&mut key[4..])?;
    ensure!(key[4..].iter().all(u8::is_ascii_hexdigit));
    let folder = tempfile::Builder::new()
        .prefix("MiniOS-Ripple-")
        .tempdir()?;
    let listener = TcpListener::bind((Ipv4Addr::LOCALHOST, 0))?;
    listener.set_nonblocking(true)?;
    println!("{}", listener.local_addr()?.port());
    io::stdout().flush()?;
    thread::spawn(|| {
        let _ = io::stdin().read_exact(&mut [0; 1]);
        STOP.store(true, Ordering::Relaxed);
    });

    let mut handles: Vec<thread::JoinHandle<()>> = Vec::new();
    while !STOP.load(Ordering::Relaxed) {
        handles.retain(|h| !h.is_finished());
        match listener.accept() {
            Ok((stream, addr)) if addr.ip().is_loopback() && handles.len() < 4 => {
                let path = folder.path().to_owned();
                handles.push(thread::spawn(move || {
                    if let Err(e) = serve(stream, key, &path) {
                        if !STOP.load(Ordering::Relaxed) {
                            eprintln!("RippleView: {e}");
                        }
                    }
                }));
            }
            Ok(_) => {}
            Err(e) if e.kind() == io::ErrorKind::WouldBlock => {
                thread::sleep(Duration::from_millis(50))
            }
            Err(e) => return Err(e.into()),
        }
    }
    drop(listener);
    let end = Instant::now() + Duration::from_secs(4);
    while handles.iter().any(|h| !h.is_finished()) && Instant::now() < end {
        thread::sleep(Duration::from_millis(20));
    }
    // The runtime releases its temporary profile shortly after Close().
    let end = Instant::now() + Duration::from_secs(5);
    while folder.path().exists() && Instant::now() < end {
        if std::fs::remove_dir_all(folder.path()).is_ok() {
            break;
        }
        thread::sleep(Duration::from_millis(100));
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::net::Shutdown;

    #[test]
    fn partial_greeting_on_an_accepted_socket() -> Result<()> {
        let listener = TcpListener::bind((Ipv4Addr::LOCALHOST, 0))?;
        let mut client = TcpStream::connect(listener.local_addr()?)?;
        let (server, _) = listener.accept()?;
        server.set_nonblocking(true)?;
        let key = *b"RPV1abcdef0123456789abcdef0123456789";
        // Split even the greeting across writes, as can happen when the
        // NAT connection reaches the listener before the first TCP payload.
        client.write_all(&key[..4])?;
        let sender = thread::spawn(move || -> io::Result<()> {
            thread::sleep(Duration::from_millis(80));
            client.write_all(&key[4..])?;
            client.shutdown(Shutdown::Write)?;
            Ok(())
        });
        let folder = tempfile::tempdir()?;
        let outcome = serve(server, key, folder.path());
        sender.join().unwrap()?;
        outcome
    }
}
