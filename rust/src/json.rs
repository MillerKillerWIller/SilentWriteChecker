//! Minimal, dependency-free JSON value model, pretty printer and parser.
//! Shared schema output is deterministic: object key order is insertion order,
//! floats are rounded to 2 decimals and printed with fixed 2 decimals.

use std::fmt::Write as _;

#[derive(Clone, Debug, PartialEq)]
pub enum Json {
    Null,
    Bool(bool),
    Int(i64),
    Float(f64),
    Str(String),
    Arr(Vec<Json>),
    Obj(Vec<(String, Json)>),
}

impl Json {
    pub fn obj() -> Json {
        Json::Obj(Vec::new())
    }

    pub fn arr() -> Json {
        Json::Arr(Vec::new())
    }

    pub fn str(v: impl Into<String>) -> Json {
        Json::Str(v.into())
    }

    pub fn opt_string(v: &Option<String>) -> Json {
        match v {
            Some(s) => Json::Str(s.clone()),
            None => Json::Null,
        }
    }

    pub fn opt_u64(v: Option<u64>) -> Json {
        match v {
            Some(x) => Json::Int(x as i64),
            None => Json::Null,
        }
    }

    pub fn opt_u32(v: Option<u32>) -> Json {
        match v {
            Some(x) => Json::Int(x as i64),
            None => Json::Null,
        }
    }

    /// Float rounded to 2 decimals (stable across Rust and C++ output).
    pub fn flt(v: f64) -> Json {
        let r = round2(v);
        Json::Float(r)
    }

    pub fn opt_f64(v: Option<f64>) -> Json {
        match v {
            Some(x) => Json::flt(x),
            None => Json::Null,
        }
    }

    #[allow(dead_code)] // used by tests and schema assertions
    pub fn get(&self, key: &str) -> Option<&Json> {
        match self {
            Json::Obj(items) => items.iter().find(|(k, _)| k == key).map(|(_, v)| v),
            _ => None,
        }
    }

    pub fn set(&mut self, key: &str, val: Json) {
        if let Json::Obj(items) = self {
            if let Some(slot) = items.iter_mut().find(|(k, _)| k == key) {
                slot.1 = val;
            } else {
                items.push((key.to_string(), val));
            }
        }
    }

    pub fn push(&mut self, val: Json) {
        if let Json::Arr(items) = self {
            items.push(val);
        }
    }

    pub fn as_str(&self) -> Option<&str> {
        match self {
            Json::Str(s) => Some(s),
            _ => None,
        }
    }

    pub fn as_i64(&self) -> Option<i64> {
        match self {
            Json::Int(i) => Some(*i),
            Json::Float(f) if f.fract() == 0.0 => Some(*f as i64),
            _ => None,
        }
    }

    pub fn as_f64(&self) -> Option<f64> {
        match self {
            Json::Int(i) => Some(*i as f64),
            Json::Float(f) => Some(*f),
            _ => None,
        }
    }

    pub fn to_pretty(&self) -> String {
        let mut out = String::new();
        self.write_pretty(&mut out, 0);
        out.push('\n');
        out
    }

    /// Single-line JSON (used for compact JSONL history records).
    pub fn to_compact(&self) -> String {
        let mut out = String::new();
        self.write_compact(&mut out);
        out
    }

    fn write_compact(&self, out: &mut String) {
        match self {
            Json::Null => out.push_str("null"),
            Json::Bool(b) => out.push_str(if *b { "true" } else { "false" }),
            Json::Int(i) => {
                let _ = write!(out, "{}", i);
            }
            Json::Float(f) => {
                let v = if f.is_finite() { round2(*f) } else { 0.0 };
                let _ = write!(out, "{:.2}", v);
            }
            Json::Str(s) => write_escaped(out, s),
            Json::Arr(items) => {
                out.push('[');
                for (i, item) in items.iter().enumerate() {
                    if i > 0 {
                        out.push(',');
                    }
                    item.write_compact(out);
                }
                out.push(']');
            }
            Json::Obj(items) => {
                out.push('{');
                for (i, (k, v)) in items.iter().enumerate() {
                    if i > 0 {
                        out.push(',');
                    }
                    write_escaped(out, k);
                    out.push(':');
                    v.write_compact(out);
                }
                out.push('}');
            }
        }
    }

    fn write_pretty(&self, out: &mut String, indent: usize) {
        match self {
            Json::Null => out.push_str("null"),
            Json::Bool(b) => out.push_str(if *b { "true" } else { "false" }),
            Json::Int(i) => {
                let _ = write!(out, "{}", i);
            }
            Json::Float(f) => {
                let v = if f.is_finite() { round2(*f) } else { 0.0 };
                let _ = write!(out, "{:.2}", v);
            }
            Json::Str(s) => write_escaped(out, s),
            Json::Arr(items) => {
                if items.is_empty() {
                    out.push_str("[]");
                    return;
                }
                out.push_str("[\n");
                for (i, item) in items.iter().enumerate() {
                    push_indent(out, indent + 2);
                    item.write_pretty(out, indent + 2);
                    if i + 1 < items.len() {
                        out.push(',');
                    }
                    out.push('\n');
                }
                push_indent(out, indent);
                out.push(']');
            }
            Json::Obj(items) => {
                if items.is_empty() {
                    out.push_str("{}");
                    return;
                }
                out.push_str("{\n");
                for (i, (k, v)) in items.iter().enumerate() {
                    push_indent(out, indent + 2);
                    write_escaped(out, k);
                    out.push_str(": ");
                    v.write_pretty(out, indent + 2);
                    if i + 1 < items.len() {
                        out.push(',');
                    }
                    out.push('\n');
                }
                push_indent(out, indent);
                out.push('}');
            }
        }
    }

    pub fn parse(text: &str) -> Result<Json, String> {
        let mut p = Parser {
            chars: text.chars().collect(),
            pos: 0,
        };
        p.skip_ws();
        let v = p.value()?;
        p.skip_ws();
        if p.pos != p.chars.len() {
            return Err(format!("trailing characters at position {}", p.pos));
        }
        Ok(v)
    }
}

pub fn round2(v: f64) -> f64 {
    if !v.is_finite() {
        return 0.0;
    }
    let r = (v * 100.0).round() / 100.0;
    if r == 0.0 {
        0.0
    } else {
        r
    }
}

fn push_indent(out: &mut String, n: usize) {
    for _ in 0..n {
        out.push(' ');
    }
}

fn write_escaped(out: &mut String, s: &str) {
    out.push('"');
    for c in s.chars() {
        match c {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            '\u{08}' => out.push_str("\\b"),
            '\u{0c}' => out.push_str("\\f"),
            c if (c as u32) < 0x20 => {
                let _ = write!(out, "\\u{:04x}", c as u32);
            }
            c => out.push(c),
        }
    }
    out.push('"');
}

struct Parser {
    chars: Vec<char>,
    pos: usize,
}

impl Parser {
    fn skip_ws(&mut self) {
        while self.pos < self.chars.len() && matches!(self.chars[self.pos], ' ' | '\t' | '\n' | '\r') {
            self.pos += 1;
        }
    }

    fn peek(&self) -> Option<char> {
        self.chars.get(self.pos).copied()
    }

    fn value(&mut self) -> Result<Json, String> {
        match self.peek() {
            Some('{') => self.object(),
            Some('[') => self.array(),
            Some('"') => Ok(Json::Str(self.string()?)),
            Some('t') => {
                self.literal("true")?;
                Ok(Json::Bool(true))
            }
            Some('f') => {
                self.literal("false")?;
                Ok(Json::Bool(false))
            }
            Some('n') => {
                self.literal("null")?;
                Ok(Json::Null)
            }
            Some(c) if c == '-' || c.is_ascii_digit() => self.number(),
            Some(c) => Err(format!("unexpected character '{}' at position {}", c, self.pos)),
            None => Err("unexpected end of JSON input".to_string()),
        }
    }

    fn literal(&mut self, lit: &str) -> Result<(), String> {
        for expected in lit.chars() {
            if self.peek() != Some(expected) {
                return Err(format!("expected '{}' at position {}", lit, self.pos));
            }
            self.pos += 1;
        }
        Ok(())
    }

    fn object(&mut self) -> Result<Json, String> {
        self.pos += 1; // '{'
        let mut items = Vec::new();
        self.skip_ws();
        if self.peek() == Some('}') {
            self.pos += 1;
            return Ok(Json::Obj(items));
        }
        loop {
            self.skip_ws();
            if self.peek() != Some('"') {
                return Err(format!("expected string key at position {}", self.pos));
            }
            let key = self.string()?;
            self.skip_ws();
            if self.peek() != Some(':') {
                return Err(format!("expected ':' at position {}", self.pos));
            }
            self.pos += 1;
            self.skip_ws();
            let val = self.value()?;
            if items.iter().any(|(k, _)| k == &key) {
                return Err(format!("duplicate key \"{}\"", key));
            }
            items.push((key, val));
            self.skip_ws();
            match self.peek() {
                Some(',') => {
                    self.pos += 1;
                }
                Some('}') => {
                    self.pos += 1;
                    return Ok(Json::Obj(items));
                }
                _ => return Err(format!("expected ',' or '}}' at position {}", self.pos)),
            }
        }
    }

    fn array(&mut self) -> Result<Json, String> {
        self.pos += 1; // '['
        let mut items = Vec::new();
        self.skip_ws();
        if self.peek() == Some(']') {
            self.pos += 1;
            return Ok(Json::Arr(items));
        }
        loop {
            self.skip_ws();
            items.push(self.value()?);
            self.skip_ws();
            match self.peek() {
                Some(',') => {
                    self.pos += 1;
                }
                Some(']') => {
                    self.pos += 1;
                    return Ok(Json::Arr(items));
                }
                _ => return Err(format!("expected ',' or ']' at position {}", self.pos)),
            }
        }
    }

    fn string(&mut self) -> Result<String, String> {
        self.pos += 1; // opening quote
        let mut out = String::new();
        loop {
            let c = match self.peek() {
                Some(c) => c,
                None => return Err("unterminated string".to_string()),
            };
            self.pos += 1;
            match c {
                '"' => return Ok(out),
                '\\' => {
                    let esc = match self.peek() {
                        Some(e) => e,
                        None => return Err("unterminated escape".to_string()),
                    };
                    self.pos += 1;
                    match esc {
                        '"' => out.push('"'),
                        '\\' => out.push('\\'),
                        '/' => out.push('/'),
                        'b' => out.push('\u{08}'),
                        'f' => out.push('\u{0c}'),
                        'n' => out.push('\n'),
                        'r' => out.push('\r'),
                        't' => out.push('\t'),
                        'u' => {
                            let code = self.hex4()?;
                            if (0xD800..0xDC00).contains(&code) {
                                // surrogate pair
                                if self.peek() != Some('\\') {
                                    return Err(format!("invalid surrogate pair at position {}", self.pos));
                                }
                                self.pos += 1;
                                if self.peek() != Some('u') {
                                    return Err(format!("invalid surrogate pair at position {}", self.pos));
                                }
                                self.pos += 1;
                                let low = self.hex4()?;
                                if !(0xDC00..0xE000).contains(&low) {
                                    return Err(format!("invalid low surrogate at position {}", self.pos));
                                }
                                let cp = 0x10000 + (((code - 0xD800) as u32) << 10) + (low - 0xDC00) as u32;
                                out.push(char::from_u32(cp).ok_or_else(|| "invalid code point".to_string())?);
                            } else {
                                out.push(char::from_u32(code as u32).ok_or_else(|| "invalid code point".to_string())?);
                            }
                        }
                        other => return Err(format!("invalid escape '\\{}' at position {}", other, self.pos)),
                    }
                }
                c if (c as u32) < 0x20 => {
                    return Err(format!("unescaped control character at position {}", self.pos));
                }
                c => out.push(c),
            }
        }
    }

    fn hex4(&mut self) -> Result<u16, String> {
        let mut val: u16 = 0;
        for _ in 0..4 {
            let c = self.peek().ok_or_else(|| "unterminated \\u escape".to_string())?;
            let d = c.to_digit(16).ok_or_else(|| format!("invalid hex digit '{}' at position {}", c, self.pos))?;
            val = (val << 4) | d as u16;
            self.pos += 1;
        }
        Ok(val)
    }

    fn number(&mut self) -> Result<Json, String> {
        let start = self.pos;
        let mut is_float = false;
        if self.peek() == Some('-') {
            self.pos += 1;
        }
        while let Some(c) = self.peek() {
            if c.is_ascii_digit() {
                self.pos += 1;
            } else if c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-' {
                // '+'/'-' only valid after exponent, but the final parse validates syntax.
                is_float = true;
                self.pos += 1;
            } else {
                break;
            }
        }
        let raw: String = self.chars[start..self.pos].iter().collect();
        if is_float {
            raw.parse::<f64>()
                .map(Json::Float)
                .map_err(|_| format!("invalid number '{}' at position {}", raw, start))
        } else {
            raw.parse::<i64>()
                .map(Json::Int)
                .map_err(|_| format!("invalid number '{}' at position {}", raw, start))
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn serializes_escaped_strings_and_pretty_layout() {
        let mut obj = Json::obj();
        obj.set("name", Json::str("a\"b\\c\n"));
        obj.set("n", Json::Int(42));
        obj.set("f", Json::flt(1.239));
        obj.set("ok", Json::Bool(true));
        obj.set("none", Json::Null);
        obj.set("arr", Json::Arr(vec![Json::Int(1), Json::Int(2)]));
        let text = obj.to_pretty();
        let expected = "{\n  \"name\": \"a\\\"b\\\\c\\n\",\n  \"n\": 42,\n  \"f\": 1.24,\n  \"ok\": true,\n  \"none\": null,\n  \"arr\": [\n    1,\n    2\n  ]\n}\n";
        assert_eq!(text, expected);
    }

    #[test]
    fn parse_roundtrip() {
        let src = r#"{"a": 1, "b": -2.5, "c": [true, false, null], "d": "x\ny\u00e4\ud83d\ude00"}"#;
        let v = Json::parse(src).expect("parse");
        assert_eq!(v.get("a").and_then(|x| x.as_i64()), Some(1));
        assert_eq!(v.get("b").and_then(|x| x.as_f64()), Some(-2.5));
        assert_eq!(v.get("d").and_then(|x| x.as_str()), Some("x\nyä😀"));
        let arr = v.get("c").unwrap();
        assert_eq!(arr, &Json::Arr(vec![Json::Bool(true), Json::Bool(false), Json::Null]));
    }

    #[test]
    fn parse_rejects_garbage() {
        assert!(Json::parse("{").is_err());
        assert!(Json::parse("{\"a\":1,}").is_err());
        assert!(Json::parse("{\"a\":1} tail").is_err());
        assert!(Json::parse("{\"a\":1,\"a\":2}").is_err());
        assert!(Json::parse("\"unterminated").is_err());
        assert!(Json::parse("nan").is_err());
        assert!(Json::parse("").is_err());
    }

    #[test]
    fn float_rounding_is_stable() {
        assert_eq!(Json::flt(-0.0).to_pretty(), "0.00\n");
        assert_eq!(Json::flt(31.854).to_pretty(), "31.85\n");
        assert_eq!(Json::flt(31.855).to_pretty(), "31.86\n");
    }
}
