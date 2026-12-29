//! Only a bounded viewport on a supported site crosses this channel. Never accept
//! JavaScript, browser commands, host paths or an arbitrary origin.
use anyhow::{ensure, Result};
use serde::Deserialize;
use serde_json::{json, Value};
use url::Url;

pub const MAX_REQUEST: usize = 32 * 1024;
pub const MAX_PICTURE: usize = 2 * 1024 * 1024;
pub const MAX_METADATA: usize = 16 * 1024;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Site {
    YouTube,
    Telegram,
    Steam,
}

impl Site {
    pub fn parse(raw: &str) -> Option<Self> {
        if raw.len() > 4096 || raw.contains('\\') || raw.chars().any(char::is_control) {
            return None;
        }
        let u = Url::parse(raw).ok()?;
        if u.scheme() != "https"
            || !u.username().is_empty()
            || u.password().is_some()
            || u.port().is_some()
        {
            return None;
        }
        match u.host_str()? {
            "youtube.com"
            | "www.youtube.com"
            | "m.youtube.com"
            | "youtu.be"
            | "consent.youtube.com" => Some(Self::YouTube),
            "web.telegram.org" => Some(Self::Telegram),
            "store.steampowered.com" => Some(Self::Steam),
            _ => None,
        }
    }

    pub fn allows(self, target: &str) -> bool {
        Self::parse(target) == Some(self)
    }
}

pub fn allowed(raw: &str) -> bool {
    Site::parse(raw).is_some()
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Request {
    #[serde(default)]
    pub url: Option<String>,
    pub w: u32,
    pub h: u32,
    pub zoom: u32,
    pub active: bool,
    #[serde(default)]
    pub sound: bool,
    #[serde(default)]
    pub events: Vec<Input>,
}

#[derive(Deserialize)]
#[serde(tag = "kind", rename_all = "lowercase", deny_unknown_fields)]
pub enum Input {
    Move {
        x: i32,
        y: i32,
        buttons: u8,
    },
    Down {
        x: i32,
        y: i32,
        clicks: u8,
    },
    Up {
        x: i32,
        y: i32,
        clicks: u8,
    },
    Wheel {
        x: i32,
        y: i32,
        delta: i32,
    },
    Key {
        key: String,
        down: bool,
        shift: bool,
    },
    Text {
        text: String,
    },
}

impl Request {
    pub fn validate(&self, first: bool) -> Result<()> {
        ensure!((240..=1440).contains(&self.w) && (120..=960).contains(&self.h));
        ensure!((60..=200).contains(&self.zoom));
        ensure!(self.events.len() <= 64);
        ensure!(
            !self.sound || (self.active && !first),
            "new and hidden views must be silent"
        );
        if first {
            ensure!(self.active && self.url.as_deref().is_some_and(allowed));
        } else {
            ensure!(self.url.is_none());
        }
        Ok(())
    }
}

impl Input {
    // These are fixed WebView2 input operations. Neither the method nor
    // the parameter schema is selected by JavaScript or a remote caller.
    pub fn message(&self, w: u32, h: u32, zoom: u32) -> Result<(&'static str, Value)> {
        // The guest addresses the captured bitmap. Input.dispatchMouseEvent
        // expects CSS pixels, which only coincide at the default zoom.
        let css = |p: i32, size: u32| p.clamp(0, size as i32 - 1) * 100 / zoom as i32;
        let point = |x, y| (css(x, w), css(y, h));
        let mouse = "Input.dispatchMouseEvent";
        Ok(match self {
            Self::Move { x, y, buttons } => {
                let (x, y) = point(*x, *y);
                (
                    mouse,
                    json!({"type":"mouseMoved","x":x,"y":y,"buttons":buttons & 1}),
                )
            }
            Self::Down { x, y, clicks } | Self::Up { x, y, clicks } => {
                let (x, y) = point(*x, *y);
                let press = matches!(self, Self::Down { .. });
                let kind = if press {
                    "mousePressed"
                } else {
                    "mouseReleased"
                };
                (
                    mouse,
                    json!({"type":kind, "x":x,"y":y,"button":"left",
                       "buttons":u8::from(press),"clickCount":(*clicks).clamp(1,2)}),
                )
            }
            Self::Wheel { x, y, delta } => {
                let (x, y) = point(*x, *y);
                (
                    mouse,
                    json!({"type":"mouseWheel","x":x,"y":y,"deltaX":0,"deltaY":(*delta).clamp(-3000,3000)}),
                )
            }
            Self::Text { text } => {
                ensure!(text.len() <= 2048 && !text.chars().any(char::is_control));
                ("Input.insertText", json!({"text":text}))
            }
            Self::Key { key, down, shift } => {
                let (code, vk, text) = match key.as_str() {
                    "SelectAll" => ("KeyA".into(), 65, ""),
                    "Enter" => ("Enter".into(), 13, "\r"),
                    "Backspace" => ("Backspace".into(), 8, ""),
                    "Delete" => ("Delete".into(), 46, ""),
                    "Tab" => ("Tab".into(), 9, ""),
                    "Escape" => ("Escape".into(), 27, ""),
                    "ArrowLeft" => ("ArrowLeft".into(), 37, ""),
                    "ArrowUp" => ("ArrowUp".into(), 38, ""),
                    "ArrowRight" => ("ArrowRight".into(), 39, ""),
                    "ArrowDown" => ("ArrowDown".into(), 40, ""),
                    "Home" => ("Home".into(), 36, ""),
                    "End" => ("End".into(), 35, ""),
                    "PageUp" => ("PageUp".into(), 33, ""),
                    "PageDown" => ("PageDown".into(), 34, ""),
                    " " => ("Space".into(), 32, " "),
                    _ => {
                        ensure!(key.chars().count() == 1 && !key.chars().any(char::is_control));
                        let c = key.chars().next().unwrap().to_ascii_uppercase();
                        let (code, vk) = if c.is_ascii_alphabetic() {
                            (format!("Key{c}"), c as i32)
                        } else if c.is_ascii_digit() {
                            (format!("Digit{c}"), c as i32)
                        } else {
                            (String::new(), 0)
                        };
                        (code, vk, key.as_str())
                    }
                };
                let kind = if !down {
                    "keyUp"
                } else if text.is_empty() {
                    "rawKeyDown"
                } else {
                    "keyDown"
                };
                let typed = if *down { text } else { "" };
                let (key, modifiers) = if key == "SelectAll" {
                    ("a", 2)
                } else {
                    (key.as_str(), if *shift { 8 } else { 0 })
                };
                (
                    "Input.dispatchKeyEvent",
                    json!({"type":kind,"key":key,"code":code,"text":typed,
                         "unmodifiedText":typed,"windowsVirtualKeyCode":vk,"modifiers":modifiers}),
                )
            }
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn supported_https_origins() {
        assert!(Site::Telegram.allows("https://web.telegram.org/k/"));
        assert!(Site::Steam.allows("https://store.steampowered.com/search/?term=game"));
        assert!(!Site::YouTube.allows("https://web.telegram.org/"));
        assert!(!Site::Steam.allows("https://www.youtube.com/"));
        assert!(!Site::Telegram.allows("https://store.steampowered.com/"));
        assert!(!allowed("https://store.steampowered.com.test/"));
        assert!(!allowed("https://web.telegram.org.invalid/"));
        assert!(!allowed("http://web.telegram.org/"));
        assert!(!allowed("https://web.telegram.org:444/"));
        assert!(!allowed("tg://resolve"));
        assert!(!allowed("steam://open/main"));
        assert!(allowed(
            "https://www.youtube.com/results?search_query=MiniOS"
        ));
        assert!(allowed("https://youtu.be/jNQXAC9IVRw"));
        for bad in [
            "http://www.youtube.com",
            "https://youtube.com.example.org/",
            "https://evil@youtube.com",
            "https://youtube.com@localhost/",
            "https://youtube.com:111/",
            "file:///tmp/a",
            "javascript:alert(1)",
            "https://www.youtube.com\\@other/",
        ] {
            assert!(!allowed(bad));
        }
    }

    #[test]
    fn sound_is_opt_in_per_active_view() {
        let mut r: Request = serde_json::from_str(
            r#"{"w":1020,"h":535,"zoom":100,"active":true,"url":"https://www.youtube.com/"}"#,
        )
        .unwrap();
        assert!(!r.sound);
        assert!(r.validate(true).is_ok());
        r.sound = true;
        assert!(r.validate(true).is_err());
        r.url = None;
        assert!(r.validate(false).is_ok());
        r.active = false;
        assert!(r.validate(false).is_err());
    }

    #[test]
    fn pointer_in_css_pixels() {
        let click = Input::Down {
            x: 552,
            y: 36,
            clicks: 1,
        };
        let (_, args) = click.message(1020, 535, 120).unwrap();
        assert_eq!(args["x"], 460);
        assert_eq!(args["y"], 30);
        let (_, args) = click.message(1020, 535, 80).unwrap();
        assert_eq!(args["x"], 690);
        assert_eq!(args["y"], 45);
    }

    #[test]
    fn input_is_typed_and_bounded() {
        let event: Input =
            serde_json::from_str(r#"{"kind":"move","x":-9,"y":800,"buttons":13}"#).unwrap();
        let (method, args) = event.message(640, 400, 100).unwrap();
        assert_eq!(method, "Input.dispatchMouseEvent");
        assert_eq!(
            (args["x"].as_i64(), args["y"].as_i64()),
            (Some(0), Some(399))
        );
        assert!(serde_json::from_str::<Input>(r#"{"kind":"execute","script":"foo"}"#).is_err());
        assert!(Input::Key {
            key: "unrecognised".into(),
            down: true,
            shift: false
        }
        .message(400, 300, 100)
        .is_err());
    }
}
