// TTOS 1.0 - Pure Ethernet / ARP / IPv4 / TCP / UDP / ICMP Frame Parser (spec rev 6 §9.5, §9.7)
// Zero allocation, zero panics, host-testable.

use crate::abi::{
    TTNET_PROTO_ARP, TTNET_PROTO_OTHER, TTOS_NET_ICMP, TTOS_NET_TCP, TTOS_NET_UDP,
};

pub const ETH_HEADER_LEN: usize = 14;
pub const ETHERTYPE_IPV4: u16 = 0x0800;
pub const ETHERTYPE_ARP: u16 = 0x0806;

pub const IP_PROTO_ICMP: u8 = 1;
pub const IP_PROTO_TCP: u8 = 6;
pub const IP_PROTO_UDP: u8 = 17;

pub const TCP_FLAG_FIN: u8 = 0x01;
pub const TCP_FLAG_SYN: u8 = 0x02;
pub const TCP_FLAG_RST: u8 = 0x04;
pub const TCP_FLAG_ACK: u8 = 0x10;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum FrameKind {
    Arp {
        src_ip: [u8; 4],
        dst_ip: [u8; 4],
    },
    Tcp {
        src_ip: [u8; 4],
        dst_ip: [u8; 4],
        src_port: u16,
        dst_port: u16,
        flags: u8,
    },
    Udp {
        src_ip: [u8; 4],
        dst_ip: [u8; 4],
        src_port: u16,
        dst_port: u16,
    },
    Icmp {
        src_ip: [u8; 4],
        dst_ip: [u8; 4],
        icmp_type: u8,
        icmp_code: u8,
    },
    IpFragment {
        src_ip: [u8; 4],
        dst_ip: [u8; 4],
        ip_proto: u8,
    },
    OtherIpv4 {
        src_ip: [u8; 4],
        dst_ip: [u8; 4],
    },
    InvalidOrOther,
}

#[derive(Clone, Copy, Debug)]
pub struct ParsedFrame {
    pub kind: FrameKind,
    pub cap_proto: u8,
    pub src_addr: [u8; 4],
    pub dst_addr: [u8; 4],
    pub src_port: u16,
    pub dst_port: u16,
}

#[inline]
fn be_u16(b: &[u8], off: usize) -> u16 {
    u16::from_be_bytes([b[off], b[off + 1]])
}

pub fn parse_ethernet(frame: &[u8]) -> ParsedFrame {
    let fallback = ParsedFrame {
        kind: FrameKind::InvalidOrOther,
        cap_proto: TTNET_PROTO_OTHER,
        src_addr: [0; 4],
        dst_addr: [0; 4],
        src_port: 0,
        dst_port: 0,
    };

    if frame.len() < ETH_HEADER_LEN {
        return fallback;
    }

    let ethertype = be_u16(frame, 12);
    let payload = &frame[ETH_HEADER_LEN..];

    if ethertype == ETHERTYPE_ARP {
        let mut src_ip = [0u8; 4];
        let mut dst_ip = [0u8; 4];
        // Standard Ethernet/IPv4 ARP packet is 28 bytes (htype=1, ptype=0x0800, hlen=6, plen=4)
        if payload.len() >= 28 && payload[4] == 6 && payload[5] == 4 {
            src_ip.copy_from_slice(&payload[14..18]);
            dst_ip.copy_from_slice(&payload[24..28]);
        }
        return ParsedFrame {
            kind: FrameKind::Arp { src_ip, dst_ip },
            cap_proto: TTNET_PROTO_ARP,
            src_addr: src_ip,
            dst_addr: dst_ip,
            src_port: 0,
            dst_port: 0,
        };
    }

    if ethertype != ETHERTYPE_IPV4 {
        return fallback;
    }

    // IPv4 header validation
    if payload.len() < 20 {
        return fallback;
    }
    let ver_ihl = payload[0];
    let version = ver_ihl >> 4;
    let ihl_words = (ver_ihl & 0x0F) as usize;
    if version != 4 || ihl_words < 5 {
        return fallback;
    }
    let ihl = ihl_words * 4;
    let total_len = be_u16(payload, 2) as usize;
    if total_len < ihl || total_len > payload.len() {
        return fallback;
    }

    let mut src_ip = [0u8; 4];
    let mut dst_ip = [0u8; 4];
    src_ip.copy_from_slice(&payload[12..16]);
    dst_ip.copy_from_slice(&payload[16..20]);

    let flags_frag = be_u16(payload, 6);
    let ip_proto = payload[9];

    // Check IP fragmentation (MF bit = 0x2000 or fragment offset != 0)
    if (flags_frag & 0x3FFF) != 0 {
        let cap_proto = match ip_proto {
            IP_PROTO_TCP => TTOS_NET_TCP as u8,
            IP_PROTO_UDP => TTOS_NET_UDP as u8,
            IP_PROTO_ICMP => TTOS_NET_ICMP as u8,
            _ => TTNET_PROTO_OTHER,
        };
        return ParsedFrame {
            kind: FrameKind::IpFragment {
                src_ip,
                dst_ip,
                ip_proto,
            },
            cap_proto,
            src_addr: src_ip,
            dst_addr: dst_ip,
            src_port: 0,
            dst_port: 0,
        };
    }

    let l4 = &payload[ihl..total_len];

    match ip_proto {
        IP_PROTO_ICMP => {
            if l4.len() < 4 {
                return fallback;
            }
            ParsedFrame {
                kind: FrameKind::Icmp {
                    src_ip,
                    dst_ip,
                    icmp_type: l4[0],
                    icmp_code: l4[1],
                },
                cap_proto: TTOS_NET_ICMP as u8,
                src_addr: src_ip,
                dst_addr: dst_ip,
                src_port: 0,
                dst_port: 0,
            }
        }
        IP_PROTO_TCP => {
            if l4.len() < 20 {
                return fallback;
            }
            let data_off = ((l4[12] >> 4) as usize) * 4;
            if data_off < 20 || data_off > l4.len() {
                return fallback;
            }
            let src_port = be_u16(l4, 0);
            let dst_port = be_u16(l4, 2);
            let flags = l4[13];
            ParsedFrame {
                kind: FrameKind::Tcp {
                    src_ip,
                    dst_ip,
                    src_port,
                    dst_port,
                    flags,
                },
                cap_proto: TTOS_NET_TCP as u8,
                src_addr: src_ip,
                dst_addr: dst_ip,
                src_port,
                dst_port,
            }
        }
        IP_PROTO_UDP => {
            if l4.len() < 8 {
                return fallback;
            }
            let udp_len = be_u16(l4, 4) as usize;
            if udp_len < 8 || udp_len > l4.len() {
                return fallback;
            }
            let src_port = be_u16(l4, 0);
            let dst_port = be_u16(l4, 2);
            ParsedFrame {
                kind: FrameKind::Udp {
                    src_ip,
                    dst_ip,
                    src_port,
                    dst_port,
                },
                cap_proto: TTOS_NET_UDP as u8,
                src_addr: src_ip,
                dst_addr: dst_ip,
                src_port,
                dst_port,
            }
        }
        _ => ParsedFrame {
            kind: FrameKind::OtherIpv4 { src_ip, dst_ip },
            cap_proto: TTNET_PROTO_OTHER,
            src_addr: src_ip,
            dst_addr: dst_ip,
            src_port: 0,
            dst_port: 0,
        },
    }
}
