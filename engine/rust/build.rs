// SPDX-License-Identifier: GPL-3.0-or-later
//
// Build script for the consolidated engine crate.
//
// The Huffman and software-renderer tables share a parser. huffman.c takes
// its frequency table from engine/hexenworld/shared/hufffreq.h, which is a
// comma-separated list of decimal floats wrapped in C comments and included
// as the initialiser of `static const float HuffFreq[256]`.  Those 256 values
// decide the shape of the Huffman tree -- BuildTree compares them with `<`,
// so one differing float can change tie-breaking and therefore every encoded
// byte -- and they are the one thing in this port that cannot be checked by
// reading C.
//
// So the header stays the single source of truth: this script parses it and
// emits the array into OUT_DIR, and the fixture replay (huffman/tests/replay.rs)
// additionally compares the emitted values against the C's table bit for bit.  A build
// script rather than a transcription removes the transcription question, and
// the replay check is what catches a bug in the *parser*.
//
// The emitted literals keep the header's decimal digits verbatim, so rustc
// rounds decimal -> f32 exactly as the C compiler rounds decimal -> float.

use std::env;
use std::fs;
use std::path::Path;

fn main() {
    println!("cargo:rerun-if-changed=build.rs");

    let manifest_dir = env::var("CARGO_MANIFEST_DIR").expect("CARGO_MANIFEST_DIR");
    if env::var_os("CARGO_FEATURE_DEBUGLOG").is_some()
        || env::var_os("CARGO_FEATURE_SV_MAIN_INIT").is_some()
        || env::var_os("CARGO_FEATURE_SV_MAIN_CONNECT").is_some()
    {
        engine_versions(&Path::new(&manifest_dir).join("../hexen2/quakedef.h"));
    }
    // engine/rust is the manifest dir for the engine archive; the test-only
    // host crate engine/rust/huffman reuses this script (build = "../build.rs")
    // and sits one level deeper, so look for the header from both.
    let header = ["../hexenworld/shared/hufffreq.h", "../../hexenworld/shared/hufffreq.h"]
        .iter()
        .map(|rel| Path::new(&manifest_dir).join(rel))
        .find(|p| p.exists())
        .unwrap_or_else(|| panic!("hufffreq.h not found relative to {manifest_dir}"));
    emit_table(&header, false);
    if env::var_os("CARGO_FEATURE_DRAW_CHARSET").is_some() {
        emit_charset(&Path::new(&manifest_dir).join("../h2shared/conchars_yellow.h"));
    }
    if env::var_os("CARGO_FEATURE_PLATFORM_WEB_SOFT").is_some()
        && env::var("CARGO_CFG_TARGET_FAMILY").is_ok_and(|v| v.split(',').any(|f| f == "wasm"))
    {
        emit_table(&Path::new(&manifest_dir).join("../h2shared/sincos.h"), true);
    }
}

// Keep qconsole.log's banner in sync with the startup console. Resolve the
// fixed %4.2f at build time; the logger needs neither varargs nor float I/O.
fn engine_versions(header: &Path) {
    println!("cargo:rerun-if-changed={}", header.display());
    println!("cargo:rerun-if-env-changed=HW_GIT_VERSION");
    let source = fs::read_to_string(header).expect("read Hexen II quakedef.h");
    let define = |name: &str| {
        source.lines().find_map(|line| {
            let mut fields = line.split_whitespace();
            if fields.next() == Some("#define") && fields.next() == Some(name) {
                fields.next()
            } else {
                None
            }
        }).unwrap_or_else(|| panic!("missing {name} in {}", header.display()))
    };
    let git = env::var("HW_GIT_VERSION").unwrap_or_default();
    let version = if git.is_empty() { define("HW_BASE_VERSION").trim_matches('"') } else { &git };
    let engine: f64 = define("ENGINE_VERSION").parse().expect("numeric ENGINE_VERSION");
    println!("cargo:rustc-env=HW_VERSION={version}");
    println!("cargo:rustc-env=ENGINE_VERSION={engine:4.2}");
    if env::var_os("CARGO_FEATURE_SV_MAIN_CONNECT").is_some() {
        let dir = env::var_os("OUT_DIR").expect("OUT_DIR");
        fs::write(Path::new(&dir).join("engine_version.rs"), format!("{engine:?}"))
            .expect("write ENGINE_VERSION");
    }
    if env::var_os("CARGO_FEATURE_SV_MAIN_INIT").is_some() {
        let mut number = 0u32;
        for key in ["HW_VERSION_MAJOR", "HW_VERSION_MINOR", "HW_VERSION_PATCH", "HW_VERSION_REV"] {
            number = number * 100 + define(key).parse::<u32>().expect(key);
        }
        let dir = env::var_os("OUT_DIR").expect("OUT_DIR");
        fs::write(Path::new(&dir).join("version_num.rs"), number.to_string()).expect("write HW_VERSION_NUM");
    }
}

// Inky's artwork and the stock glyph hashes have one checked-in data
// source, also consumed by the standalone atlas test. Rust checks lengths.
fn emit_charset(header: &Path) {
    println!("cargo:rerun-if-changed={}", header.display());
    let source = fs::read_to_string(header).expect("read conchars_yellow.h");
    let mut out = String::new();
    for (table, declaration) in [
        ("conchars_yellow_hi[", "YELLOW_HI: [u8; 16384]"),
        ("conchars_red_hash[256]", "RED_HASH: [u64; 256]"),
    ] {
        let (_, tail) = source.split_once(table).expect("charset table");
        let (_, body) = tail.split_once('{').expect("charset opening brace");
        let (values, _) = body.split_once('}').expect("charset closing brace");
        out.push_str(&format!("static {declaration} = [{}];\n", values.replace("ULL", "")));
    }
    let dir = env::var_os("OUT_DIR").expect("OUT_DIR");
    fs::write(Path::new(&dir).join("conchars.rs"), out).expect("write charset tables");
}

fn emit_table(header: &Path, sincos: bool) {
    println!("cargo:rerun-if-changed={}", header.display());

    let source = fs::read_to_string(header)
        .unwrap_or_else(|e| panic!("cannot read {}: {e}", header.display()));

    // Strip /* ... */ comments: the header carries the table's own history in
    // a commented-out block ahead of the live values, and that block has the
    // same shape as the real one.
    let mut stripped = String::with_capacity(source.len());
    let mut in_comment = false;
    let mut chars = source.chars().peekable();
    while let Some(c) = chars.next() {
        if in_comment {
            if c == '*' && chars.peek() == Some(&'/') {
                chars.next();
                in_comment = false;
            }
        } else if c == '/' && chars.peek() == Some(&'*') {
            chars.next();
            in_comment = true;
            // A comment becomes one space, never nothing.  Splicing the two
            // halves of a literal back together would turn
            // `0.14473/*x*/691` into a different, valid-looking number, and
            // the digit check below would not notice.
            stripped.push(' ');
        } else {
            stripped.push(c);
        }
    }
    assert!(!in_comment, "unterminated comment in {}", header.display());

    let values: Vec<&str> = stripped
        .split(',')
        .map(|v| v.trim())
        .filter(|v| !v.is_empty())
        .collect();

    let count = if sincos { 4096 } else { 256 };
    assert_eq!(values.len(), count, "{}: expected {count} values", header.display());

    // Only the trigonometric table has signed values and exact ones.
    for v in &values {
        let digits = if sincos { v.strip_prefix('-').unwrap_or(v) } else { *v };
        let ok = (digits.starts_with("0.") || (sincos && digits == "1.000000"))
            && digits.len() >= 3
            && digits[2..].bytes().all(|b| b.is_ascii_digit());
        assert!(ok, "{}: {:?} is not a plain decimal literal", header.display(), v);
    }

    // The generated file carries the source table’s
    // copyright lines, read from it rather than restated here, like every
    // hand-written port (scripts/check-rust-notices.sh).
    let holders: Vec<&str> = source
        .lines()
        .map(|l| l.trim_start().trim_start_matches(['/', '*']).trim())
        .filter(|l| l.starts_with("Copyright"))
        .collect();
    assert!(!holders.is_empty(), "{}: no Copyright line", header.display());

    let mut out = String::from("// SPDX-License-Identifier: GPL-2.0-or-later\n//\n");
    for h in &holders {
        out.push_str(&format!("// {h}\n"));
    }
    out.push_str("//\n");
    let file = if sincos {
        out.push_str("#[no_mangle]\npub static sincos_tab: [f32; 4096] = [\n");
        "sincos.rs"
    } else {
        out.push_str("pub(crate) const HUFF_FREQ: [f32; 256] = [\n");
        "hufffreq.rs"
    };
    for v in &values {
        out.push_str(&format!("    {}f32,\n", v));
    }
    out.push_str("];\n");

    let out_dir = env::var("OUT_DIR").expect("OUT_DIR");
    fs::write(Path::new(&out_dir).join(file), out).expect("write generated table");
}