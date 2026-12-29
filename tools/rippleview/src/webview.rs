//! One private WebView2 controller on a dedicated STA per Ripple tab.
//! The controller only renders its own content. No access to existing Edge
//! windows, accounts, browser profiles or the Windows desktop is needed.
use crate::protocol::{Request, Site, MAX_PICTURE};
use anyhow::{anyhow, bail, ensure, Context, Result};
use std::{
    cell::Cell,
    path::Path,
    rc::Rc,
    sync::atomic::{AtomicBool, AtomicUsize, Ordering},
    time::{Duration, Instant},
};
use webview2_com::{Microsoft::Web::WebView2::Win32::*, *};
use windows::{
    core::{w, Interface, BOOL, HSTRING, PCWSTR, PWSTR},
    Win32::{
        Foundation::{HGLOBAL, HWND, RECT},
        System::Com::{
            CoInitializeEx, CoUninitialize, IStream, StructuredStorage::CreateStreamOnHGlobal,
            COINIT_APARTMENTTHREADED, STREAM_SEEK_END, STREAM_SEEK_SET,
        },
        UI::WindowsAndMessaging::*,
    },
};

pub static STOP: AtomicBool = AtomicBool::new(false);

pub struct Apartment;

impl Apartment {
    pub fn open() -> Result<Self> {
        unsafe {
            CoInitializeEx(None, COINIT_APARTMENTTHREADED).ok()?;
        }
        Ok(Self)
    }
}
impl Drop for Apartment {
    fn drop(&mut self) {
        unsafe { CoUninitialize() };
    }
}

struct Parent(HWND);
impl Drop for Parent {
    fn drop(&mut self) {
        unsafe {
            let _ = DestroyWindow(self.0);
        }
    }
}

pub fn pump() -> Result<()> {
    ensure!(!STOP.load(Ordering::Relaxed), "launcher closed");
    let mut msg = MSG::default();
    unsafe {
        for _ in 0..128 {
            if !PeekMessageW(&mut msg, None, 0, 0, PM_REMOVE).as_bool() {
                break;
            }
            ensure!(msg.message != WM_QUIT, "window closed");
            let _ = TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    Ok(())
}

// All callbacks execute on this same apartment. A bounded wait continues
// pumping messages even if the renderer stops responding or QEMU exits.
fn wait<T>(result: Rc<Cell<Option<windows::core::Result<T>>>>, timeout: u64) -> Result<T> {
    let limit = Instant::now() + Duration::from_secs(timeout);
    loop {
        pump()?;
        if let Some(done) = result.take() {
            return Ok(done?);
        }
        ensure!(Instant::now() < limit, "WebView2 timeout");
        unsafe {
            MsgWaitForMultipleObjectsEx(None, 20, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }
    }
}

fn string_from(
    f: impl FnOnce(*mut PWSTR) -> windows::core::Result<()>,
) -> windows::core::Result<String> {
    let mut raw = PWSTR::null();
    f(&mut raw)?;
    if raw.is_null() {
        return Ok(String::new());
    }
    Ok(CoTaskMemPWSTR::from(raw).to_string())
}

// A single pending preview lets WebView2 prepare the next frame while
// MiniOS decodes the current one. Never accumulate a queue of old frames.
struct Preview {
    stream: IStream,
    done: Rc<Cell<Option<windows::core::Result<()>>>>,
    start: Instant,
}

impl Preview {
    fn begin(web: &ICoreWebView2_18) -> Result<Self> {
        let done = Rc::new(Cell::new(None));
        let output = done.clone();
        unsafe {
            let stream = CreateStreamOnHGlobal(HGLOBAL::default(), true)?;
            web.CapturePreview(
                COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_JPEG,
                &stream,
                &CapturePreviewCompletedHandler::create(Box::new(move |status| {
                    output.set(Some(status));
                    Ok(())
                })),
            )?;
            Ok(Self {
                stream,
                done,
                start: Instant::now(),
            })
        }
    }

    // Return a metadata-only response for a slow frame so that the tab
    // remains responsive to navigation, muting and closing while loading.
    fn poll(&self) -> Result<Option<Vec<u8>>> {
        let end = Instant::now() + Duration::from_millis(55);
        loop {
            pump()?;
            if let Some(status) = self.done.take() {
                status?;
                break;
            }
            ensure!(
                self.start.elapsed() < Duration::from_secs(15),
                "preview timeout"
            );
            if Instant::now() >= end {
                return Ok(None);
            }
            unsafe {
                MsgWaitForMultipleObjectsEx(None, 8, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            }
        }
        unsafe {
            let mut size = 0;
            self.stream.Seek(0, STREAM_SEEK_END, Some(&mut size))?;
            ensure!(
                size > 0 && size <= MAX_PICTURE as u64,
                "invalid preview size"
            );
            self.stream.Seek(0, STREAM_SEEK_SET, None)?;
            let mut bytes = vec![0u8; size as usize];
            let mut count = 0;
            self.stream
                .Read(bytes.as_mut_ptr().cast(), size as u32, Some(&mut count))
                .ok()?;
            ensure!(count as u64 == size, "incomplete preview");
            Ok(Some(bytes))
        }
    }
}

static NEXT_PROFILE: AtomicUsize = AtomicUsize::new(0);

pub struct View {
    site: Site,
    web: ICoreWebView2_18,
    control: ICoreWebView2Controller4,
    parent: Parent,
    ready: Rc<Cell<bool>>,
    error: Rc<Cell<bool>>,
    blocked: Rc<Cell<bool>>,
    size: (u32, u32, u32),
    active: bool,
    muted: bool,
    silent: bool,
    started: Instant,
    last: Vec<u8>,
    preview: Option<Preview>,
}

impl Drop for View {
    fn drop(&mut self) {
        unsafe {
            let _ = self.web.SetIsMuted(true);
            let _ = self.control.Close();
        }
    }
}

impl View {
    pub fn new(folder: &Path, request: &Request) -> Result<Self> {
        let url = request.url.as_deref().context("missing initial URL")?;
        let site = Site::parse(url).context("unsupported site")?;
        // Credentials, cookies and service workers never migrate between tabs
        // or the user's installed browsers. The launcher owns this temporary root.
        let folder = folder.join(format!(
            "tab-{}",
            NEXT_PROFILE.fetch_add(1, Ordering::Relaxed)
        ));
        unsafe {
            let parent = Parent(CreateWindowExW(
                WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                w!("STATIC"),
                w!("Ripple video"),
                WS_POPUP,
                -20000,
                -20000,
                request.w as i32,
                request.h as i32,
                None,
                None,
                None,
                None,
            )?);
            let created = Rc::new(Cell::new(None));
            let output = created.clone();
            let settings: ICoreWebView2EnvironmentOptions =
                CoreWebView2EnvironmentOptions::default().into();
            settings.SetLanguage(w!("uk-UA"))?;
            CreateCoreWebView2EnvironmentWithOptions(
                PCWSTR::null(),
                &HSTRING::from(folder.as_os_str()),
                &settings,
                &CreateCoreWebView2EnvironmentCompletedHandler::create(Box::new(
                    move |status, env| {
                        output.set(Some(status.map(|_| env)));
                        Ok(())
                    },
                )),
            )?;
            let env = wait(created, 15)?
                .context("no WebView2 environment")?
                .cast::<ICoreWebView2Environment10>()?;
            let options = env.CreateCoreWebView2ControllerOptions()?;
            options.SetIsInPrivateModeEnabled(true)?;
            let created = Rc::new(Cell::new(None));
            let output = created.clone();
            env.CreateCoreWebView2ControllerWithOptions(
                parent.0,
                &options,
                &CreateCoreWebView2ControllerCompletedHandler::create(Box::new(
                    move |status, ctrl| {
                        output.set(Some(status.map(|_| ctrl)));
                        Ok(())
                    },
                )),
            )?;
            let control = wait(created, 15)?
                .context("no WebView2 controller")?
                .cast::<ICoreWebView2Controller4>()?;
            control.SetShouldDetectMonitorScaleChanges(false)?;
            control.SetRasterizationScale(1.0)?;
            control.SetAllowExternalDrop(false)?;
            let web = control.CoreWebView2()?.cast::<ICoreWebView2_18>()?;
            // Mute the whole controller before the first navigation. HTML
            // media controls cannot change this independent application mute.
            web.SetIsMuted(true)?;
            let settings = web.Settings()?.cast::<ICoreWebView2Settings4>()?;
            settings.SetAreHostObjectsAllowed(false)?;
            settings.SetIsWebMessageEnabled(false)?;
            settings.SetAreDevToolsEnabled(false)?;
            settings.SetAreDefaultContextMenusEnabled(false)?;
            settings.SetAreDefaultScriptDialogsEnabled(false)?;
            settings.SetIsPasswordAutosaveEnabled(false)?;
            settings.SetIsGeneralAutofillEnabled(false)?;
            settings.SetAreBrowserAcceleratorKeysEnabled(false)?;
            settings.SetIsStatusBarEnabled(false)?;
            settings.SetIsBuiltInErrorPageEnabled(false)?;

            let mut result = Self {
                site,
                web,
                control,
                parent,
                ready: Rc::new(Cell::new(false)),
                error: Rc::new(Cell::new(false)),
                blocked: Rc::new(Cell::new(false)),
                size: (0, 0, 0),
                active: false,
                muted: true,
                silent: site != Site::YouTube || std::env::var_os("RIPPLEVIEW_SILENT").is_some(),
                started: Instant::now(),
                last: Vec::new(),
                preview: None,
            };
            result.configure_events()?;
            if site == Site::YouTube {
                let installed = Rc::new(Cell::new(None));
                let output = installed.clone();
                result.web.AddScriptToExecuteOnDocumentCreated(
                    &HSTRING::from(include_str!("player.js")),
                    &AddScriptToExecuteOnDocumentCreatedCompletedHandler::create(Box::new(
                        move |status, _| {
                            output.set(Some(status));
                            Ok(())
                        },
                    )),
                )?;
                wait(installed, 2)?;
            }
            result.resize(request)?;
            result.web.Navigate(&HSTRING::from(url))?;
            Ok(result)
        }
    }

    fn configure_events(&self) -> Result<()> {
        let web = &self.web;
        let site = self.site;
        let mut token = 0;
        let blocked = self.blocked.clone();
        let ready = self.ready.clone();
        let error = self.error.clone();
        unsafe {
            web.add_NavigationStarting(
                &NavigationStartingEventHandler::create(Box::new(move |_, arg| {
                    if let Some(arg) = arg {
                        let url = string_from(|s| arg.Uri(s)).unwrap_or_default();
                        if !site.allows(&url) {
                            blocked.set(true);
                            arg.SetCancel(true)?;
                        } else {
                            blocked.set(false);
                            ready.set(false);
                            error.set(false);
                        }
                    }
                    Ok(())
                })),
                &mut token,
            )?;
            let ready = self.ready.clone();
            let error = self.error.clone();
            web.add_ContentLoading(
                &ContentLoadingEventHandler::create(Box::new(move |_, arg| {
                    if let Some(arg) = arg {
                        let mut bad = BOOL::default();
                        arg.IsErrorPage(&mut bad)?;
                        error.set(bad.as_bool());
                        ready.set(!bad.as_bool());
                    }
                    Ok(())
                })),
                &mut token,
            )?;
            let ready = self.ready.clone();
            let error = self.error.clone();
            let blocked = self.blocked.clone();
            web.add_NavigationCompleted(
                &NavigationCompletedEventHandler::create(Box::new(move |_, arg| {
                    if let Some(arg) = arg {
                        let mut success = BOOL::default();
                        arg.IsSuccess(&mut success)?;
                        if !success.as_bool() && !ready.get() && !blocked.get() {
                            let mut reason = COREWEBVIEW2_WEB_ERROR_STATUS::default();
                            arg.WebErrorStatus(&mut reason)?;
                            if reason != COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED {
                                error.set(true);
                            }
                        }
                    }
                    Ok(())
                })),
                &mut token,
            )?;
            let blocked = self.blocked.clone();
            web.add_NewWindowRequested(
                &NewWindowRequestedEventHandler::create(Box::new(move |_, arg| {
                    if let Some(arg) = arg {
                        arg.SetHandled(true)?;
                        blocked.set(true);
                    }
                    Ok(())
                })),
                &mut token,
            )?;
            web.add_DownloadStarting(
                &DownloadStartingEventHandler::create(Box::new(|_, arg| {
                    if let Some(arg) = arg {
                        arg.SetCancel(true)?;
                        arg.SetHandled(true)?;
                    }
                    Ok(())
                })),
                &mut token,
            )?;
            web.add_PermissionRequested(
                &PermissionRequestedEventHandler::create(Box::new(|_, arg| {
                    if let Some(arg) = arg {
                        arg.SetState(COREWEBVIEW2_PERMISSION_STATE_DENY)?;
                    }
                    Ok(())
                })),
                &mut token,
            )?;
            web.add_LaunchingExternalUriScheme(
                &LaunchingExternalUriSchemeEventHandler::create(Box::new(|_, arg| {
                    if let Some(arg) = arg {
                        arg.SetCancel(true)?;
                    }
                    Ok(())
                })),
                &mut token,
            )?;
            web.add_BasicAuthenticationRequested(
                &BasicAuthenticationRequestedEventHandler::create(Box::new(|_, arg| {
                    if let Some(arg) = arg {
                        arg.SetCancel(true)?;
                    }
                    Ok(())
                })),
                &mut token,
            )?;
            web.add_ClientCertificateRequested(
                &ClientCertificateRequestedEventHandler::create(Box::new(|_, arg| {
                    if let Some(arg) = arg {
                        arg.SetCancel(true)?;
                        arg.SetHandled(true)?;
                    }
                    Ok(())
                })),
                &mut token,
            )?;
            web.add_ServerCertificateErrorDetected(
                &ServerCertificateErrorDetectedEventHandler::create(Box::new(|_, arg| {
                    if let Some(arg) = arg {
                        arg.SetAction(COREWEBVIEW2_SERVER_CERTIFICATE_ERROR_ACTION_CANCEL)?;
                    }
                    Ok(())
                })),
                &mut token,
            )?;
        }
        Ok(())
    }

    fn resize(&mut self, r: &Request) -> Result<()> {
        unsafe {
            if (r.w, r.h, r.zoom) != self.size {
                SetWindowPos(
                    self.parent.0,
                    None,
                    0,
                    0,
                    r.w as i32,
                    r.h as i32,
                    SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOZORDER,
                )?;
                self.control.SetBounds(RECT {
                    left: 0,
                    top: 0,
                    right: r.w as i32,
                    bottom: r.h as i32,
                })?;
                self.control.SetZoomFactor(r.zoom as f64 / 100.0)?;
                self.size = (r.w, r.h, r.zoom);
                self.last.clear();
                self.preview = None;
            }
            let muted = self.silent || !r.active || !r.sound;
            if self.muted != muted {
                self.web.SetIsMuted(muted)?;
                self.muted = muted;
            }
            if self.active != r.active {
                self.preview = None;
                self.control.SetIsVisible(r.active)?;
                // Focus belongs to the guest. Never bring a native Windows
                // window to the foreground to focus this offscreen tab.
                self.command(
                    "Emulation.setFocusEmulationEnabled",
                    serde_json::json!({"enabled":r.active}),
                )?;
                self.active = r.active;
            }
        }
        Ok(())
    }

    fn command(&self, method: &'static str, params: serde_json::Value) -> Result<()> {
        let result = Rc::new(Cell::new(None));
        let output = result.clone();
        unsafe {
            self.web.CallDevToolsProtocolMethod(
                &HSTRING::from(method),
                &HSTRING::from(params.to_string()),
                &CallDevToolsProtocolMethodCompletedHandler::create(Box::new(move |status, _| {
                    output.set(Some(status));
                    Ok(())
                })),
            )?;
        }
        wait(result, 3)
    }

    pub fn exchange(&mut self, request: &Request) -> Result<(Vec<u8>, &[u8])> {
        self.resize(request)?;
        let mut muted = BOOL::default();
        unsafe {
            self.web.IsMuted(&mut muted)?;
        }
        ensure!(!self.muted || muted.as_bool(), "controller failed to mute");
        if self.error.get() {
            bail!("navigation failed");
        }
        let mut changed = false;
        let mut url = String::new();
        let mut title = String::new();
        let mut audio = BOOL::default();
        if request.active && self.ready.get() {
            for event in &request.events {
                if !self.ready.get() {
                    break;
                }
                let (method, params) = event.message(request.w, request.h, request.zoom)?;
                self.command(method, params)?;
            }
            if self.ready.get() {
                if self.preview.is_none() {
                    self.preview = Some(Preview::begin(&self.web)?);
                }
                let picture = self.preview.as_ref().unwrap().poll()?;
                unsafe {
                    url = string_from(|s| self.web.Source(s))?;
                    ensure!(self.site.allows(&url), "unexpected source");
                    if self.site == Site::Telegram {
                        // Never put a conversation title or a chat fragment in
                        // the guest's address history, bookmarks or task switcher.
                        url = "https://web.telegram.org/k/".into();
                        title = "Telegram Web".into();
                    } else {
                        title = string_from(|s| self.web.DocumentTitle(s))?
                            .chars()
                            .take(160)
                            .collect();
                    }
                    self.web.IsDocumentPlayingAudio(&mut audio)?;
                }
                if let Some(picture) = picture {
                    self.preview = None;
                    if self.last != picture {
                        self.last = picture;
                        changed = true;
                    }
                    if audio.as_bool() && self.ready.get() {
                        self.preview = Some(Preview::begin(&self.web)?);
                    }
                }
            }
        } else if request.active && self.last.is_empty() && self.started.elapsed().as_secs() > 30 {
            return Err(anyhow!("page took too long"));
        }
        let meta = serde_json::to_vec(&serde_json::json!({
            "url":url,"title":title,"blocked":self.blocked.get(),"audio":audio.as_bool(),
            "loading":!self.ready.get() || self.last.is_empty(), "muted":muted.as_bool(), "silent":self.silent
        }))?;
        Ok((meta, if changed { &self.last } else { &[] }))
    }
}
