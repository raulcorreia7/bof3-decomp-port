//! `bof3-reference DISC.cue FRAME[,FRAME...] OUT [PRESS...]`: boots the disc in psx-machine and,
//! at each FRAME (vertical blanks since power-on), writes VRAM (1024x512, 5-bit channels widened
//! to 8) as the PPM `OUT` with `{}` replaced by the frame. Each PRESS is `MASK@FROM-UNTIL`, a hex
//! pad mask held on those frames.

use std::io::Write;

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let args: Vec<String> = std::env::args().collect();
    if args.len() < 4 {
        eprintln!("usage: bof3-reference DISC.cue FRAME[,FRAME...] OUT_{{}}.ppm [MASK@FROM-UNTIL...]");
        std::process::exit(2);
    }
    let mut dumps: Vec<u64> = args[2].split(',').map(str::parse).collect::<Result<_, _>>()?;
    dumps.sort_unstable();
    let frames = *dumps.last().unwrap();
    let presses: Vec<(u16, u64, u64)> = args[4..]
        .iter()
        .map(|p| {
            let (mask, span) = p.split_once('@').expect("MASK@FROM-UNTIL");
            let (from, until) = span.split_once('-').expect("MASK@FROM-UNTIL");
            (u16::from_str_radix(mask, 16).expect("hex mask"), from.parse().unwrap(), until.parse().unwrap())
        })
        .collect();
    let mut machine = psx_machine::Machine::boot_image(&args[1])?;
    while machine.frame() < frames {
        let frame = machine.frame();
        if dumps.contains(&frame) {
            dump(&machine, &args[3].replace("{}", &frame.to_string()))?;
            dump_display(&machine, &args[3].replace("{}", &frame.to_string()))?;
            if let Ok(range) = std::env::var("BOF3_RAM") {
                let (from, len) = range.split_once(':').expect("ADDR:LEN");
                let from = usize::from_str_radix(from, 16)? & 0x1F_FFFF;
                let len = usize::from_str_radix(len, 16)?;
                std::fs::write(args[3].replace("{}", &frame.to_string()).replace(".ppm", ".ram"), &machine.ram()[from..from + len])?;
            }
        }
        machine.kernel_mut().buttons =
            presses.iter().filter(|(_, from, until)| (*from..*until).contains(&frame)).fold(0, |m, p| m | p.0);
        let next = frame + 1;
        machine
            .run_until(|m| m.frame() >= next, 2_000_000)
            .map_err(|halt| format!("stopped at frame {frame}: {halt}"))?;
    }
    dump(&machine, &args[3].replace("{}", &frames.to_string()))?;
    dump_display(&machine, &args[3].replace("{}", &frames.to_string()))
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
