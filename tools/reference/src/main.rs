//! `bof3-reference DISC.cue AT[,AT...] OUT [PRESS...]`: boots the disc in psx-machine and, at each
//! AT, writes VRAM (1024x512, 5-bit channels widened to 8) as the PPM `OUT` with `{}` replaced by
//! AT (`/` becomes `_`). AT is a VBlank count since power-on, or `display:K+N`: N VBlanks after the
//! K-th time the display turns on after being off for at least two VBlanks. Each PRESS is
//! `MASK@FROM-UNTIL`, a hex pad mask held on those VBlanks.

use std::io::Write;

const DISPLAY_OFF_DEBOUNCE: u64 = 2;
const MAX_VBLANKS: u64 = 100_000;

struct At {
    text: String,
    edge: usize,
    offset: u64,
}

fn parse_at(text: &str) -> At {
    let (edge, offset) = match text.strip_prefix("display:") {
        Some(rest) => {
            let (k, n) = rest.split_once('+').unwrap_or((rest, "0"));
            (k.parse().expect("display:K+N"), n.parse().expect("display:K+N"))
        }
        None => (0, text.parse().expect("a VBlank count or display:K+N")),
    };
    At { text: text.to_string(), edge, offset }
}

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let args: Vec<String> = std::env::args().collect();
    if args.len() < 4 {
        eprintln!("usage: bof3-reference DISC.cue AT[,AT...] OUT_{{}}.ppm [MASK@FROM-UNTIL...]");
        std::process::exit(2);
    }
    let mut pending: Vec<At> = args[2].split(',').map(parse_at).collect();
    let presses: Vec<(u16, u64, u64)> = args[4..]
        .iter()
        .map(|p| {
            let (mask, span) = p.split_once('@').expect("MASK@FROM-UNTIL");
            let (from, until) = span.split_once('-').expect("MASK@FROM-UNTIL");
            (u16::from_str_radix(mask, 16).expect("hex mask"), from.parse().unwrap(), until.parse().unwrap())
        })
        .collect();
    let mut machine = psx_machine::Machine::boot_image(&args[1])?;
    let mut edges: Vec<u64> = Vec::new();
    let mut off_run = 0u64;
    while !pending.is_empty() {
        let frame = machine.frame();
        if frame >= MAX_VBLANKS {
            return Err(format!("{} never happened", pending[0].text).into());
        }
        machine.kernel_mut().buttons =
            presses.iter().filter(|(_, from, until)| (*from..*until).contains(&frame)).fold(0, |m, p| m | p.0);
        let next = frame + 1;
        machine
            .run_until(|m| m.frame() >= next, 2_000_000)
            .map_err(|halt| format!("stopped at frame {frame}: {halt}"))?;
        let now = machine.frame();
        let display_on = machine.bus().gpu.status() & (1 << 23) == 0;
        if display_on && off_run >= DISPLAY_OFF_DEBOUNCE {
            edges.push(now);
        }
        off_run = if display_on { 0 } else { off_run + 1 };
        let mut i = 0;
        while i < pending.len() {
            let at = &pending[i];
            let base = if at.edge == 0 { Some(0) } else { edges.get(at.edge - 1).copied() };
            if base.is_some_and(|b| now >= b + at.offset) {
                let path = args[3].replace("{}", &at.text.replace('/', "_"));
                dump(&machine, &path)?;
                dump_display(&machine, &path)?;
                if let Ok(range) = std::env::var("BOF3_RAM") {
                    let (from, len) = range.split_once(':').expect("ADDR:LEN");
                    let from = usize::from_str_radix(from, 16)? & 0x1F_FFFF;
                    let len = usize::from_str_radix(len, 16)?;
                    std::fs::write(path.replace(".ppm", ".ram"), &machine.ram()[from..from + len])?;
                }
                pending.remove(i);
            } else {
                i += 1;
            }
        }
    }
    Ok(())
}

fn dump_display(machine: &psx_machine::Machine, vram_path: &str) -> Result<(), Box<dyn std::error::Error>> {
    let frame = machine.display();
    let mut out = std::io::BufWriter::new(std::fs::File::create(vram_path.replace(".ppm", ".display.ppm"))?);
    write!(out, "P6\n{} {}\n255\n", frame.width, frame.height)?;
    for px in frame.rgba.chunks_exact(4) {
        out.write_all(&px[..3])?;
    }
    Ok(())
}

fn dump(machine: &psx_machine::Machine, path: &str) -> Result<(), Box<dyn std::error::Error>> {
    let mut out = std::io::BufWriter::new(std::fs::File::create(path)?);
    write!(out, "P6\n1024 512\n255\n")?;
    for &px in machine.vram() {
        let widen = |c: u16| ((c << 3) | (c >> 2)) as u8;
        out.write_all(&[widen(px & 31), widen((px >> 5) & 31), widen((px >> 10) & 31)])?;
    }
    Ok(())
}
