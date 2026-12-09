//! `digest`: runs a PS1 disc in `psx-machine` and writes per-VBlank 64-bit FNV-1a state digests
//! (RAM, scratchpad, VRAM, SPU RAM, audio PCM) and the display-enable bit as tab-separated lines
//! matching `bof3 --digest-log`.

use std::fs::File;
use std::io::{BufWriter, Write};

const FNV1A_64_OFFSET_BASIS: u64 = 14695981039346656037;
const FNV1A_64_PRIME: u64 = 1099511628211;
const VBLANK_BUDGET: u64 = 2_000_000;

fn fnv1a_64_bytes(data: &[u8]) -> u64 {
    let mut hash = FNV1A_64_OFFSET_BASIS;
    for &byte in data {
        hash ^= u64::from(byte);
        hash = hash.wrapping_mul(FNV1A_64_PRIME);
    }
    hash
}

fn fnv1a_64_u16_le(data: &[u16]) -> u64 {
    let mut hash = FNV1A_64_OFFSET_BASIS;
    for &word in data {
        for byte in word.to_le_bytes() {
            hash ^= u64::from(byte);
            hash = hash.wrapping_mul(FNV1A_64_PRIME);
        }
    }
    hash
}

fn fnv1a_64_i16_le(data: &[i16]) -> u64 {
    let mut hash = FNV1A_64_OFFSET_BASIS;
    for &sample in data {
        for byte in sample.to_le_bytes() {
            hash ^= u64::from(byte);
            hash = hash.wrapping_mul(FNV1A_64_PRIME);
        }
    }
    hash
}

fn parse_press(spec: &str) -> Result<(u16, u64, u64), String> {
    let (mask, span) = spec.split_once('@').ok_or_else(|| format!("bad press: {spec}"))?;
    let (from, until) = span.split_once('-').ok_or_else(|| format!("bad press: {spec}"))?;
    let mask = u16::from_str_radix(mask, 16).map_err(|e| format!("bad mask {mask}: {e}"))?;
    let from = from.parse::<u64>().map_err(|e| format!("bad frame {from}: {e}"))?;
    let until = until.parse::<u64>().map_err(|e| format!("bad frame {until}: {e}"))?;
    Ok((mask, from, until))
}

const BUTTONS: [(&str, u16); 16] = [
    ("select", 0x0001),
    ("l3", 0x0002),
    ("r3", 0x0004),
    ("start", 0x0008),
    ("up", 0x0010),
    ("right", 0x0020),
    ("down", 0x0040),
    ("left", 0x0080),
    ("l2", 0x0100),
    ("r2", 0x0200),
    ("l1", 0x0400),
    ("r1", 0x0800),
    ("triangle", 0x1000),
    ("circle", 0x2000),
    ("cross", 0x4000),
    ("square", 0x8000),
];

fn parse_hold(line: &str) -> Result<(u16, u64, u64), String> {
    let words: Vec<&str> = line.split_whitespace().collect();
    let [_at, from, _hold, buttons @ .., _for, len] = words.as_slice() else {
        return Err(format!("expected \"at N hold BUTTONS for N\": {line}"));
    };
    let mut mask = 0;
    for name in buttons {
        mask |= BUTTONS
            .iter()
            .find(|(button, _)| button == name)
            .ok_or_else(|| format!("unknown button {name}"))?
            .1;
    }
    let from = from.parse::<u64>().map_err(|e| format!("bad frame {from}: {e}"))?;
    let len = len.parse::<u64>().map_err(|e| format!("bad length {len}: {e}"))?;
    Ok((mask, from, from + len))
}

struct Config {
    disc: String,
    frames: u64,
    out_path: String,
    mcr_path: Option<String>,
    presses: Vec<(u16, u64, u64)>,
}

fn parse_args() -> Result<Config, String> {
    let args: Vec<String> = std::env::args().collect();
    let mut disc = None;
    let mut frames = 120u64;
    let mut out_path = None;
    let mut mcr_path = None;
    let mut presses = Vec::new();
    let mut i = 1;
    while i < args.len() {
        match args[i].as_str() {
            "--disc" if i + 1 < args.len() => {
                disc = Some(args[i + 1].clone());
                i += 2;
            }
            "--frames" if i + 1 < args.len() => {
                frames = args[i + 1].parse().map_err(|e| format!("bad --frames: {e}"))?;
                i += 2;
            }
            "--out" if i + 1 < args.len() => {
                out_path = Some(args[i + 1].clone());
                i += 2;
            }
            "--mcr" if i + 1 < args.len() => {
                mcr_path = Some(args[i + 1].clone());
                i += 2;
            }
            "--input" if i + 1 < args.len() => {
                let text = std::fs::read_to_string(&args[i + 1])
                    .map_err(|e| format!("cannot read input script: {e}"))?;
                for line in text.lines() {
                    let code = line.split('#').next().unwrap_or("").trim();
                    if !code.is_empty() {
                        presses.push(parse_hold(code)?);
                    }
                }
                i += 2;
            }
            "--press" if i + 1 < args.len() => {
                presses.push(parse_press(&args[i + 1])?);
                i += 2;
            }
            other => return Err(format!("unknown argument: {other}")),
        }
    }
    Ok(Config {
        disc: disc.ok_or_else(|| "missing --disc <path>".to_string())?,
        frames,
        out_path: out_path.ok_or_else(|| "missing --out <path>".to_string())?,
        mcr_path,
        presses,
    })
}

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let cfg = parse_args().map_err(|msg| {
        eprintln!("usage: digest --disc DISC.cue --frames N --out FILE [--mcr FILE] [--input FILE] [--press MASK@FROM-UNTIL]");
        msg
    })?;
    let mut machine = psx_machine::Machine::boot_image(&cfg.disc)?;
    machine.enable_audio_render(true);
    if let Some(mcr) = &cfg.mcr_path {
        machine.load_memcard(0, mcr)?;
    }
    let mut out = BufWriter::new(File::create(&cfg.out_path)?);
    writeln!(out, "vblank\tram\tscratchpad\tvram\tspu_ram\taudio_pcm\tdisplay")?;

    while machine.frame() < cfg.frames {
        let frame = machine.frame();
        machine.kernel_mut().buttons = cfg
            .presses
            .iter()
            .filter(|(_, from, until)| (*from..*until).contains(&frame))
            .fold(0u16, |mask, p| mask | p.0);
        let next = frame + 1;
        machine
            .run_until(|m| m.frame() >= next, VBLANK_BUDGET)
            .map_err(|halt| format!("stopped at frame {frame}: {halt}"))?;

        let ram_hash = fnv1a_64_bytes(machine.ram());
        let sp_hash = fnv1a_64_bytes(machine.scratchpad());
        let vram_hash = fnv1a_64_u16_le(machine.vram());
        let spu_hash = fnv1a_64_bytes(machine.bus().spu.ram());
        let pcm_hash = fnv1a_64_i16_le(machine.last_vblank_pcm());
        writeln!(
            out,
            "{}\t{:016x}\t{:016x}\t{:016x}\t{:016x}\t{:016x}\t{}",
            machine.frame(),
            ram_hash,
            sp_hash,
            vram_hash,
            spu_hash,
            pcm_hash,
            u8::from(machine.bus().gpu.status() & (1 << 23) == 0)
        )?;
    }
    out.flush()?;
    Ok(())
}
