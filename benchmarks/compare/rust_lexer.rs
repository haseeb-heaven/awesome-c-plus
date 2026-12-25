// Minimal Python tokenizer used only as a third-language baseline for
// python-parser's lexer benchmark. Same input file, fresh process,
// hand-written scanner (no crates). Counts NAME / NUMBER / STRING / OP /
// NEWLINE tokens and skips comments, blank lines and whitespace.

use std::env;
use std::fs;

fn is_ident_start(b: u8) -> bool {
    b.is_ascii_alphabetic() || b == b'_' || b >= 0x80
}

fn is_ident(b: u8) -> bool {
    b.is_ascii_alphanumeric() || b == b'_' || b >= 0x80
}

fn main() {
    let path = env::args().nth(1).expect("usage: rust_lexer <file.py>");
    let src = fs::read(&path).expect("read source");
    let b = &src;
    let n = b.len();
    let mut i = 0usize;
    let mut tokens: u64 = 0;
    while i < n {
        let c = b[i];
        if c == b' ' || c == b'\t' || c == b'\r' {
            i += 1;
        } else if c == b'#' {
            while i < n && b[i] != b'\n' {
                i += 1;
            }
        } else if c == b'\n' {
            tokens += 1;
            i += 1;
        } else if c == b'"' || c == b'\'' {
            let quote = c;
            let triple = i + 2 < n && b[i + 1] == quote && b[i + 2] == quote;
            i += if triple { 3 } else { 1 };
            while i < n {
                if b[i] == b'\\' {
                    i += 2;
                    continue;
                }
                if triple {
                    if i + 2 < n && b[i] == quote && b[i + 1] == quote && b[i + 2] == quote {
                        i += 3;
                        break;
                    }
                    i += 1;
                } else {
                    if b[i] == b'\n' {
                        break;
                    }
                    if b[i] == quote {
                        i += 1;
                        break;
                    }
                    i += 1;
                }
            }
            tokens += 1;
        } else if is_ident_start(c) {
            while i < n && is_ident(b[i]) {
                i += 1;
            }
            tokens += 1;
        } else if c.is_ascii_digit() {
            while i < n && (b[i].is_ascii_alphanumeric() || b[i] == b'_' || b[i] == b'.') {
                i += 1;
            }
            tokens += 1;
        } else {
            // operators / punctuation (longest-match for two-char ops)
            let two = if i + 1 < n { &b[i..i + 2] } else { &b[i..i + 1] };
            let is_two = matches!(
                two,
                b"**" | b"//" | b"==" | b"!=" | b"<=" | b">=" | b"->" | b":=" | b"<<" | b">>" | b"+="
                    | b"-=" | b"*=" | b"/=" | b"%=" | b"&=" | b"|=" | b"^=" | b"@="
            );
            i += if is_two { 2 } else { 1 };
            tokens += 1;
        }
    }
    println!("tokens: {}", tokens);
}
