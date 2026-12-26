// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1996-1997 Id Software, Inc.
// Copyright (C) 1999,2004 contributors of the QuakeForge project
// Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
// Copyright (C) 2026 Hexenwail contributors.
// From hw_utils/hwmaster/{master,cmds,common,sys_unix,sys_win}.c
use super::Master;
use hexen_tools::{
    hw::{resolve, PORT_SERVER},
    os_error,
};
use std::{
    fs::File,
    io::{self, BufRead, BufReader, BufWriter, Write},
    net::{Ipv4Addr, SocketAddrV4},
    path::Path,
    sync::mpsc::{self, Receiver},
    thread,
};

pub(super) struct Filter {
    from: SocketAddrV4,
    to: SocketAddrV4,
}

// Unlike the map compiler's COM_Parse, this one treats ':' as part of a word.
fn tokens(mut text: &str) -> impl Iterator<Item = &str> {
    std::iter::from_fn(move || loop {
        text = text.trim_start_matches(|c| c <= ' ');
        if text.is_empty() || text.starts_with("//") {
            return None;
        }
        if let Some(comment) = text.strip_prefix("/*") {
            text = comment.split_once("*/")?.1;
            continue;
        }
        let (word, rest) = if let Some(quoted) = text.strip_prefix('"') {
            quoted.split_once('"').unwrap_or((quoted, ""))
        } else {
            text.split_once(|c| c <= ' ').unwrap_or((text, ""))
        };
        text = rest;
        return Some(word);
    })
}

impl Master {
    pub(super) fn filtered(&self, mut addr: SocketAddrV4) -> SocketAddrV4 {
        // Both matching and substitution use only the IP. A server can host
        // several games on different ports, even behind a single NAT rule.
        if *addr.ip() == Ipv4Addr::LOCALHOST {
            if !self.local.is_unspecified() {
                addr.set_ip(self.local);
            }
        } else if let Some(rule) = self.filters.iter().find(|r| r.from.ip() == addr.ip()) {
            addr.set_ip(*rule.to.ip());
        }
        addr
    }

    fn add(&mut self, from: &str, to: &str) -> Result<(), String> {
        let mut source = resolve(from, PORT_SERVER)?;
        let target = resolve(to, 0)?;
        // Legacy filters.ini resets the source port, not the target, when
        // the destination has no port. Preserve this on round trips.
        if target.port() == 0 {
            source.set_port(PORT_SERVER);
        }
        if self.filters.iter().any(|r| r.from.ip() == source.ip()) {
            println!("{from} already defined\n");
        } else {
            println!("Added filter {from}\t\t{to}");
            self.filters.push(Filter { from: source, to: target });
        }
        Ok(())
    }

    fn remove(&mut self, from: &str) {
        if let Ok(addr) = resolve(from, 0) {
            if let Some(i) = self.filters.iter().position(|r| r.from.ip() == addr.ip()) {
                self.filters.remove(i);
                println!("Removed {from}\n");
                return;
            }
        }
        println!("Cannot find {from}\n");
    }

    fn filter(&mut self, args: &[&str]) {
        match args {
            ["remove", from, ..] => self.remove(from),
            ["remove"] => println!("Invalid command parameters. Usage:\nfilter remove x.x.x.x:port\n"),
            ["clear", ..] => {
                println!("Removed all filters\n");
                self.filters.clear();
            }
            ["add"] | ["add", _] => {
                println!("Invalid command parameters. Usage:\nfilter add x.x.x.x:port x.x.x.x:port\n");
            }
            ["add", from, to] | [from, to] => {
                if let Err(message) = self.add(from, to) {
                    println!("{message}");
                }
            }
            [from] => self.remove(from),
            _ => {
                if self.filters.is_empty() {
                    println!("No filter");
                }
                for r in self.filters.iter().rev() {
                    println!("{}\t\t{}", r.from, r.to);
                }
                println!();
            }
        }
    }

    // Return true immediately on quit; commands after it must not take effect.
    pub(super) fn execute(&mut self, line: &str) -> bool {
        let mut quoted = false;
        for command in line.split(|c| {
            if c == '"' {
                quoted = !quoted;
            }
            c == ';' && !quoted
        }) {
            let mut words = tokens(command);
            match words.next() {
                None => (),
                Some("quit") => return true,
                Some("clear") => {
                    self.servers.clear();
                    println!("Cleared the server list\n");
                }
                Some("list") => {
                    for (addr, _) in &self.servers {
                        println!("\t{addr}");
                    }
                }
                Some("filter") => {
                    // Only the subcommand and two operands are significant.
                    let mut args = [""; 3];
                    let mut len = 0;
                    for word in words.take(args.len()) {
                        args[len] = word;
                        len += 1;
                    }
                    self.filter(&args[..len]);
                }
                Some(other) => println!("Unknown command: {other}"),
            }
        }
        false
    }

    pub(super) fn load(&mut self, path: &Path) -> Result<(), String> {
        let file = match File::open(path) {
            Ok(f) => f,
            Err(e) if e.kind() == io::ErrorKind::NotFound => return Ok(()),
            Err(e) => return Err(format!("{}: {}", path.display(), os_error(&e))),
        };
        // Each row is filter data, not a second console command stream.
        lines(BufReader::new(file), |line| {
            let mut args = tokens(line);
            if let (Some(from), Some(to)) = (args.next(), args.next()) {
                if let Err(message) = self.add(from, to) {
                    println!("{message}");
                }
            }
            true
        })
        .map_err(|e| format!("{}: {}", path.display(), os_error(&e)))
    }

    pub(super) fn save(&self, path: &Path) -> Result<(), String> {
        let write = || -> io::Result<()> {
            let mut file = BufWriter::new(File::create(path)?);
            let eol = if cfg!(windows) { "\r\n" } else { "\n" };
            for r in self.filters.iter().rev() {
                write!(file, "{} {}{eol}", r.from, r.to)?;
            }
            file.flush()
        };
        write().map_err(|e| format!("{}: {}", path.display(), os_error(&e)))
    }
}

// Keep the original bounded console editor. Discard the entire overlong line
// so its suffix can't accidentally be interpreted as a new command.
fn lines(input: impl BufRead, mut accept: impl FnMut(&str) -> bool) -> io::Result<()> {
    let mut buf = [0; 256];
    let mut len = 0;
    for b in input.bytes().chain(std::iter::once(Ok(b'\n'))) {
        match b? {
            b'\r' | b'\n' => {
                if len > 0 && len < buf.len() && !accept(&String::from_utf8_lossy(&buf[..len])) {
                    break;
                }
                len = 0;
            }
            _ if len == buf.len() => (),
            8 => len = len.saturating_sub(1),
            b => {
                buf[len] = b;
                len += 1;
                if len == buf.len() {
                    println!("\nConsole input too long!");
                }
            }
        }
    }
    Ok(())
}

// A blocked terminal (or EOF when run as a daemon) must never stop UDP or
// expiry. Bound the queue so a redirected stdin cannot outrun the master.
pub(super) fn console() -> Result<Receiver<String>, String> {
    let (tx, rx) = mpsc::sync_channel(32);
    thread::Builder::new()
        .name("console".into())
        .spawn(move || {
            if let Err(e) = lines(io::stdin().lock(), |line| tx.send(line.to_owned()).is_ok()) {
                println!("Sys_ConsoleInput: {}", os_error(&e));
            }
        })
        .map_err(|e| format!("Sys_ConsoleInput: {}", os_error(&e)))?;
    Ok(rx)
}
