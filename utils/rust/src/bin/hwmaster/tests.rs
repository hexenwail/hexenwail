// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Hexenwail contributors.
use super::*;

fn loopback() -> UdpSocket {
    let socket = UdpSocket::bind((Ipv4Addr::LOCALHOST, 0)).unwrap();
    socket.set_read_timeout(Some(Duration::from_secs(2))).unwrap();
    socket
}

#[test]
fn both_queries_keep_registration_order_and_network_byte_order() {
    let mut m = Master::new(Ipv4Addr::new(127, 0, 0, 2));
    let master = loopback();
    let client = loopback();
    let SocketAddr::V4(to) = client.local_addr().unwrap() else { unreachable!() };
    let now = Instant::now();
    let a = SocketAddrV4::new(Ipv4Addr::LOCALHOST, 0x1234);
    let b = SocketAddrV4::new(Ipv4Addr::LOCALHOST, 0x89ab);
    m.packet(&master, a, b"\xffk", now);
    m.packet(&master, b, b"\xffa\n1\n0\n", now);
    m.packet(&master, a, b"\xffa", now);
    let query = |m: &mut Master, data: &[u8], expected: &[u8]| {
        m.packet(&master, to, data, now);
        let mut buf = [0; MAX_DATAGRAM];
        let (n, from) = client.recv_from(&mut buf).unwrap();
        assert_eq!(from, master.local_addr().unwrap());
        assert_eq!(&buf[..7], b"\xff\xff\xff\xff\xffd\n");
        assert_eq!(&buf[7..n], expected);
    };
    query(&mut m, b"\xffc", &[127, 0, 0, 2, 0x89, 0xab, 127, 0, 0, 2, 0x12, 0x34]);
    m.packet(&master, b, b"\xffC", now);
    query(&mut m, b"\0y", &[127, 0, 0, 2, 0x12, 0x34]);
    m.execute("list; clear");
    query(&mut m, b"\0y", &[]);
}

#[test]
fn refresh_and_expiry_are_per_endpoint_and_strict() {
    let mut m = Master::new(Ipv4Addr::UNSPECIFIED);
    let socket = loopback();
    let a = SocketAddrV4::new(Ipv4Addr::LOCALHOST, 1);
    let b = SocketAddrV4::new(Ipv4Addr::LOCALHOST, 2);
    let t = Instant::now();
    m.packet(&socket, a, b"\xffk", t);
    m.packet(&socket, b, b"\xffa", t);
    m.packet(&socket, b, b"\xffk", t + Duration::from_secs(10));
    m.expire(t + Duration::from_secs(450));
    assert_eq!(m.servers.len(), 2);
    m.expire(t + Duration::from_secs(451));
    assert_eq!(m.servers.len(), 1);
    assert_eq!(m.servers[0].0, b);
    m.expire(t + Duration::from_secs(461));
    assert!(m.servers.is_empty());
}

#[test]
fn malformed_datagrams_cannot_register_servers() {
    let mut m = Master::new(Ipv4Addr::UNSPECIFIED);
    let socket = loopback();
    let addr = SocketAddrV4::new(Ipv4Addr::LOCALHOST, 1234);
    let now = Instant::now();
    m.packet(&socket, addr, b"\xff", now);
    m.packet(&socket, addr, &[b'a'; MAX_UDP_PACKET], now);
    assert!(m.servers.is_empty());
}

#[test]
fn commands_and_persisted_filters_match_ips_without_replacing_ports() {
    let mut m = Master::new(Ipv4Addr::UNSPECIFIED);
    assert!(!m.execute("filter /* from */ \"127.0.0.3:9\" 127.0.0.4:7;filter add 127.0.0.5 127.0.0.6"));
    m.execute("filter add 127.0.0.3:1 127.0.0.7;filter remove 127.0.0.5:11");
    assert!(m.execute("\"unknown;clear\";quit;filter clear"));
    let dir = env::temp_dir().join(format!("hwmaster-test-{}", std::process::id()));
    fs::create_dir(&dir).unwrap();
    let file = dir.join("filters.ini");
    m.save(&file).unwrap();
    let saved = fs::read_to_string(&file).unwrap();
    m.execute("filter clear");
    m.load(&file).unwrap();
    let from = "127.0.0.3:43567".parse().unwrap();
    let mapped = m.filtered(from);
    m.execute("filter 127.0.0.3");
    m.save(&file).unwrap();
    let empty = fs::read(&file).unwrap();
    fs::remove_file(file).unwrap();
    fs::remove_dir(dir).unwrap();
    assert_eq!(saved.trim_end(), "127.0.0.3:9 127.0.0.4:7");
    assert_eq!(mapped, "127.0.0.4:43567".parse().unwrap());
    assert_eq!(m.filtered(from), from);
    assert!(empty.is_empty());
}
