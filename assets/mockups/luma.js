// Scenes of the mockups.  index.html?scene=<name>&theme=light|dark[&accent=...][&wall=...]
const q = new URLSearchParams(location.search);
const theme = q.get('theme') || 'light', scene = q.get('scene') || 'desktop';
document.documentElement.dataset.theme = theme;
document.documentElement.dataset.accent = q.get('accent') || 'tide';
const wall = (q.get('wall') || 'horizon') + '-' + theme;
const DIST = '../dist/';

const sym = (n, size = 16, style = '') => `<svg class="sym" viewBox="0 0 20 20" style="width:${size}px;height:${size}px;${style}" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round">${SYMBOLS[n] || console.log('no symbol ' + n)}</svg>`;
const appIcon = (n, size) => `<img src="${DIST}Icons/apps/${n}.svg"${size ? ` style="width:${size}px;height:${size}px"` : ''}>`;
const fileIcon = (n, size) => `<img src="${DIST}Icons/files/${n}.svg"${size ? ` style="width:${size}px;height:${size}px"` : ''}>`;

// Window buttons are lamps: off, half, full.  Under the pointer they light up.
function lamps(state = 'rest') {
    const c = state === 'inactive' ? 'var(--text-disabled)' : 'var(--text-secondary)';
    const ring = `<circle cx="10" cy="10" r="5.25" fill="none" stroke="${c}" stroke-width="1.5"/>`;
    const rest = [ring, ring + `<path d="M4.75 10a5.25 5.25 0 0 0 10.5 0z" fill="${c}"/>`, `<circle cx="10" cy="10" r="6" fill="${c}"/>`];
    const glyph = ['M7.25 7.25l5.5 5.5M12.75 7.25l-5.5 5.5', 'M6.5 10h7', 'M10.75 6.5h2.75v2.75M9.25 13.5H6.5v-2.75M13.25 6.75l-2.5 2.5M6.75 13.25l2.5-2.5'];
    return `<div class="lamps">${rest.map((r, i) => {
        let body = r;
        if (state.startsWith('hover')) {
            const lit = +state.slice(5) === i;
            const fill = lit ? (i ? 'var(--lumen)' : 'var(--danger-fill)') : 'var(--track)';
            const ink = lit ? (i ? 'var(--on-lumen)' : 'var(--on-accent)') : 'var(--text-secondary)';
            body = `<circle cx="10" cy="10" r="8" fill="${fill}"/><path d="${glyph[i]}" fill="none" stroke="${ink}" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"/>`;
        }
        return `<i><svg width="20" height="20">${body}</svg></i>`;
    }).join('')}</div>`;
}

const logo = `<svg viewBox="0 0 64 64" fill="currentColor"><path d="M6.49 37A26 26 0 1 1 57.51 37 56 56 0 0 0 6.49 37z"/><path d="M7.84 41.6A56 56 0 0 1 56.16 41.6 26 26 0 0 1 7.84 41.6z"/></svg>`;
const menubar = (app, menus, open = '', extra = '') => `<div class="menubar"><span class="logo ${open === 'logo' ? 'on' : ''}">${logo}</span><span class="b">${app}</span>${
    menus.map(m => `<span class="${m === open ? 'on' : ''}">${m}</span>`).join('')}<div class="grow"></div>
    <span class="status">${sym('ethernet')}</span><span class="status">${sym('volume-2')}</span><span class="status ${open === 'cc' ? 'on' : ''}">${sym('sliders')}</span>
    <span class="status ${extra}">${sym('bell')}</span><span class="m">Tue 14 Jul&ensp;10:24</span></div>`;

const DOCK = ['launcher', 'files', 'browser', 'terminal', 'editor', 'photos', 'player', 'calendar', 'activity', 'appcenter', 'settings'];
const dock = (run, active, tip) => `<div class="dock">${DOCK.map(n => `<div class="${n === active ? 'act' : run.includes(n) ? 'run' : ''}">${appIcon(n)}${
    n === tip ? `<div class="tip" style="bottom:66px;left:50%;transform:translateX(-50%)">${n[0].toUpperCase() + n.slice(1)}</div>` : ''}</div>`).join('')}<div class="sep"></div><div>${appIcon('trash-full')}</div></div>`;

const item = (icon, label, on) => `<div class="item ${on ? 'on' : ''}">${icon.includes('<') ? icon : sym(icon)}<span>${label}</span></div>`;
const FILES = [['folder-pictures', 'Подорож до Карпат', '48 items'], ['folder', 'Kernel notes', '12 items'], ['folder', 'Invoices', '31 items'], ['folder', 'Drafts', '6 items'],
    ['document', 'Roadmap 0.3.txt', '18 KB'], ['image', 'dunes-study.jpg', '2.1 MB'], ['code', 'scheduler.c', '41 KB'], ['archive', 'fonts.zip', '486 KB'],
    ['audio', 'Evening tide.wav', '34 MB'], ['config', 'network.conf', '1 KB'], ['package', 'notes-1.4.mpk', '220 KB'], ['video', 'demo.gif', '5.6 MB']];

function filesWindow(active, x, y, w, h, selected = 4) {
    return `<div class="window ${active ? '' : 'back'}" style="left:${x}px;top:${y}px;width:${w}px;height:${h}px">
    <div class="title tall">${lamps(active ? 'rest' : 'inactive')}<div class="tools" style="position:absolute;left:92px">
      <div class="tool">${sym('chevron-left')}</div><div class="tool off">${sym('chevron-right')}</div></div><span>Documents</span>
      <div class="tools" style="position:absolute;right:10px;gap:8px"><div class="seg icons"><div class="on">${sym('view-icons')}</div><div>${sym('view-list')}</div><div>${sym('view-columns')}</div></div>
      <div class="field toolbar-search" style="width:150px">${sym('search')}<span class="ph">Search</span></div></div></div>
    <div class="split"><div class="side"><h4>Places</h4>${item('home', 'Home')}${item('desktop', 'Desktop')}${item('documents', 'Documents', true)}${item('download', 'Downloads')}${item('pictures', 'Pictures')}${item('music', 'Music')}
      <h4>Volumes</h4>${item('disk', 'MiniOS')}${item('disk-external', 'Backup')}<h4>System</h4>${item('apps', 'Applications')}${item('trash', 'Trash')}</div>
    <div class="body" style="display:flex;flex-direction:column"><div class="grid" style="flex:1;align-content:start;min-height:0;overflow:hidden">${FILES.map((f, i) => `<div class="file ${i === selected && active ? 'on' : ''}">${fileIcon(f[0])}<span>${f[1]}</span><small>${f[2]}</small></div>`).join('')}</div>
      <div class="pathbar">${sym('disk', 14)}MiniOS${sym('chevron-right', 10)}Users${sym('chevron-right', 10)}olena${sym('chevron-right', 10)}Documents<div class="grow"></div>12 items, 389 MB free</div></div></div></div>`;
}

function themeCard(name, mode, on) {
    const light = mode === 'light', half = mode === 'auto';
    const win = (l) => `<div style="position:absolute;left:22px;top:18px;width:78px;height:50px;border-radius:5px;background:${l ? '#F4F3F0' : '#262523'};box-shadow:0 0 0 1px rgba(0,0,0,.25),0 4px 8px rgba(0,0,0,.25)"><div style="height:10px;border-radius:5px 5px 0 0;background:${l ? '#fff' : '#383633'}"></div><div style="position:absolute;left:6px;top:16px;width:18px;height:4px;border-radius:2px;background:var(--accent)"></div><div style="position:absolute;left:6px;top:24px;width:18px;height:4px;border-radius:2px;background:${l ? '#CFCBC3' : '#57534D'}"></div><div style="position:absolute;left:32px;top:16px;width:38px;height:26px;border-radius:3px;background:${l ? '#fff' : '#1C1B1A'}"></div></div>`;
    const pane = (l, clip) => `<div style="position:absolute;inset:0;background:url(${DIST}Wallpapers/thumbnails/horizon-${l ? 'light' : 'dark'}.jpg) center/cover;${clip}">${win(l)}</div>`;
    return `<div style="text-align:center"><div style="width:124px;height:78px;border-radius:9px;overflow:hidden;position:relative;margin-bottom:8px">${half ? pane(true, '') + pane(false, 'clip-path:inset(0 0 0 50%)') : pane(light, '')}</div>
      <div class="row" style="justify-content:center;gap:7px"><div class="box round ${on ? 'on' : ''}"></div><span class="${on ? 'm' : ''}">${name}</span></div></div>`;
}

const ACCENTS = ['tide', 'cobalt', 'iris', 'rose', 'ember', 'honey', 'moss', 'graphite'];
function settingsWindow(active, x, y, w = 660, h = 520, state = 'rest') {
    const small = (n) => appIcon(n, 20);
    return `<div class="window full ${active ? '' : 'back'}" style="left:${x}px;top:${y}px;width:${w}px;height:${h}px;flex-direction:row">
    <div style="position:absolute;left:0;top:0;height:48px;width:184px">${lamps(active ? state : 'inactive')}</div>
    <div class="side"><div class="field toolbar-search" style="width:100%;margin-bottom:10px">${sym('search')}<span class="ph">Search</span></div>
      ${item('user', 'Olena Kovalenko')}<div style="height:8px"></div>${item('palette', 'Appearance', true)}${item('wallpaper', 'Wallpaper')}${item('dock', 'Dock and menu bar')}${item('display', 'Display')}${item('volume-2', 'Sound')}${item('keyboard', 'Keyboard')}${item('mouse', 'Mouse')}${item('ethernet', 'Network')}${item('users', 'Users')}${item('clock', 'Date and time')}${item('refresh', 'Updates')}${item('info', 'About')}</div>
    <div style="flex:1;display:flex;flex-direction:column;min-width:0"><div class="title tall" style="border-radius:0 12px 0 0">Appearance</div>
    <div class="page"><div class="card"><div class="line" style="padding:16px 14px 12px;justify-content:space-evenly">${themeCard('Light', 'light', theme === 'light')}${themeCard('Dark', 'dark', theme === 'dark')}${themeCard('Automatic', 'auto', false)}</div></div>
      <div class="card"><div class="line"><span class="grow">Accent colour</span><div class="row" style="gap:10px">${ACCENTS.map(a => `<div class="swatch accent-${a} ${a === (q.get('accent') || 'tide') ? 'on' : ''}"></div>`).join('')}</div></div>
      <div class="line"><span class="grow">Interface size</span><div class="seg"><div>90%</div><div class="on">100%</div><div>125%</div><div>150%</div></div></div></div>
      <div class="card"><div class="line"><div class="grow">Transparency<div class="cap ter">Menus, the dock and panels let the wallpaper through</div></div><div class="switch on"></div></div>
      <div class="line"><span class="grow">Reduce motion</span><div class="switch"></div></div>
      <div class="line"><span style="width:150px">Dock size</span><div class="slider"><i style="width:46%"></i><b style="left:46%"></b></div></div></div></div></div></div>`;
}

const desktopIcons = `<div style="position:absolute;right:14px;top:44px;width:104px">${[['disk', 'MiniOS'], ['disk-external', 'Backup'], ['folder', 'Проєкти']].map(i => `<div class="file" style="margin-bottom:12px">${fileIcon(i[0])}<span class="label m">${i[1]}</span></div>`).join('')}</div>`;
const FILE_MENUS = ['File', 'Edit', 'View', 'Go', 'Window', 'Help'];
const mi = (label, key = '', cls = '', icon = '') => `<div class="${cls}">${icon ? sym(icon) : ''}<span>${label}</span><span class="ter">${key}</span></div>`;

const scenes = {
    desktop: () => menubar('Settings', ['File', 'Edit', 'View', 'Window', 'Help']) + desktopIcons + filesWindow(false, 48, 58, 740, 470) + settingsWindow(true, 484, 172, 660, 536, 'hover1') + dock(['files', 'terminal'], 'settings'),
    files: () => menubar('Files', FILE_MENUS) + desktopIcons + settingsWindow(false, 470, 60, 660, 536) + filesWindow(true, 90, 150, 780, 530) + dock(['settings', 'terminal'], 'files'),
    menu: () => menubar('Files', FILE_MENUS, 'File') + desktopIcons + filesWindow(true, 250, 110, 780, 520) + `
      <div class="menu" style="left:104px;top:29px;width:252px">${mi('New window', 'Ctrl+N', '', 'window-new')}${mi('New folder', 'Ctrl+Shift+N', 'on', 'folder-new')}${mi('Open', 'Enter', '', 'folder-open')}${mi('Open with', sym('chevron-right', 12), '', 'apps')}<hr>${mi('Rename', 'F2', '', 'rename')}${mi('Duplicate', 'Ctrl+D', '', 'duplicate')}${mi('Compress', '', '', 'archive')}${mi('Share', '', 'dis', 'share')}<hr>${mi('Get info', 'Ctrl+I', '', 'info')}${mi('Move to trash', 'Delete', '', 'trash')}<hr>${mi('Close window', 'Ctrl+W', '', 'close')}</div>
      <div class="menu" style="left:800px;top:380px;width:196px">${mi('New folder')}${mi('Paste', 'Ctrl+V')}<hr><div>${sym('check', 14, 'margin-left:-2px;margin-right:-5px')}<span>Sort by name</span></div><div style="padding-left:27px"><span>Sort by date</span></div><div style="padding-left:27px"><span>Sort by size</span></div><hr>${mi('View options')}</div>` + dock(['settings', 'terminal'], 'files'),
    launcher: () => {
        const apps = [['files', 'Files'], ['terminal', 'Terminal'], ['browser', 'Browser'], ['editor', 'Editor'], ['notes', 'Notes'], ['calculator', 'Calculator'], ['calendar', 'Calendar'], ['clock', 'Clock'], ['photos', 'Photos'], ['player', 'Player'], ['paint', 'Paint'], ['screenshot', 'Screenshot'],
            ['studio', 'Studio'], ['devtools', 'DevTools'], ['activity', 'Activity'], ['diskutil', 'Disks'], ['archive', 'Archiver'], ['sysinfo', 'System info'], ['appcenter', 'App Center'], ['settings', 'Settings'], ['help', 'Help'], ['mines', 'Mines'], ['matrix', 'Matrix'], ['tbf', 'TBF']];
        return menubar('Desktop', ['File', 'Edit', 'View', 'Go', 'Help']) + desktopIcons + `<div class="panel" style="left:270px;width:740px;bottom:86px;height:528px;padding:18px">
        <div class="field lit" style="height:36px;font-size:15px;border-radius:9px;margin-bottom:16px;padding:0 12px">${sym('search', 18, 'color:var(--text-secondary)')}<div class="caret"></div><span class="ph" style="margin-left:-6px">Search applications, files and settings</span></div>
        <div style="display:grid;grid-template-columns:repeat(6,1fr);gap:6px">${apps.map((a, i) => `<div style="text-align:center;padding:9px 0 7px;border-radius:10px;${i === 0 ? 'background:var(--hover)' : ''}">${appIcon(a[0], 56)}<div style="margin-top:3px" class="${i === 0 ? 'm' : ''}">${a[1]}</div></div>`).join('')}</div>
        <div class="row cap ter" style="position:absolute;left:20px;right:20px;bottom:14px"><span class="grow">24 applications</span>Enter to open, arrows to move, Esc to close</div></div>` + dock(['files'], 'launcher');
    },
    login: () => {
        const avatar = (name, accent, size) => `<svg class="accent-${accent}" width="${size}" height="${size}" viewBox="0 0 64 64" style="display:block"><circle cx="32" cy="32" r="32" style="fill:var(--accent)"/><path d="M1.5 42a62 62 0 0 1 61 0A32 32 0 0 1 1.5 42z" fill="#000" fill-opacity=".2"/><text x="32" y="${name.length > 1 ? 39 : 40}" text-anchor="middle" font-size="22" font-weight="600" fill="#fff" font-family="Inter">${name}</text></svg>`;
        return `<div class="scrim"></div><div class="label" style="position:absolute;top:92px;width:100%;text-align:center"><div style="font:600 76px/84px Inter;letter-spacing:-2.5px">10:24</div><div style="font:500 17px/24px Inter;margin-top:2px">Tuesday, 14 July</div></div>
        <div style="position:absolute;left:0;right:0;top:404px;display:flex;flex-direction:column;align-items:center">
          <div style="border-radius:50%;box-shadow:0 0 0 3px rgba(255,255,255,.9),0 8px 24px rgba(0,0,0,.35)">${avatar('OK', 'tide', 92)}</div>
          <div class="label" style="font:600 20px/26px Inter;margin:14px 0 12px">Olena Kovalenko</div>
          <div class="field" style="width:248px;height:36px;border-radius:18px;padding:0 4px 0 16px;background:var(--m-menu);backdrop-filter:var(--f-menu);box-shadow:0 0 0 1px rgba(255,255,255,.25),0 4px 16px rgba(0,0,0,.25)"><span style="letter-spacing:3px;font-size:10px">●●●●●●</span><div class="caret" style="margin-left:-6px"></div><div class="grow"></div>
            <div style="width:28px;height:28px;border-radius:14px;background:var(--accent);color:#fff;display:grid;place-items:center">${sym('arrow-right')}</div></div></div>
        <div style="position:absolute;bottom:52px;left:0;right:0;display:flex;justify-content:center;gap:44px">${[['TS', 'moss', 'Taras'], ['G', 'graphite', 'Guest']].map(u => `<div style="text-align:center;opacity:.92">${avatar(u[0], u[1], 44)}<div class="label cap" style="margin-top:6px">${u[2]}</div></div>`).join('')}</div>
        <div class="label row" style="position:absolute;left:24px;bottom:22px;gap:8px"><span style="width:20px">${logo}</span><span class="m">MiniOS</span></div>
        <div class="label row" style="position:absolute;right:24px;bottom:22px;gap:20px">${sym('accessibility', 20)}<span class="m">EN</span>${sym('sleep', 20)}${sym('restart', 20)}${sym('power', 20)}</div>`;
    },
    components: () => {
        const cell = (name, ...items) => `<div style="margin-bottom:15px"><div class="cap ter" style="margin-bottom:7px">${name}</div><div class="row" style="gap:10px;flex-wrap:wrap">${items.join('')}</div></div>`;
        const btn = (label, cls = '') => `<div class="btn ${cls}">${label}</div>`;
        const box = (cls, inner = '') => `<div class="box ${cls}">${inner}</div>`;
        const slider = (cls, at) => `<div class="slider ${cls}" style="width:120px;flex:none"><i style="width:${at}%"></i><b style="left:${at}%"></b></div>`;
        const field = (cls, inner) => `<div class="field ${cls}" style="width:150px">${inner}</div>`;
        const bar = (state) => `<div style="position:relative;width:100px;height:26px;background:var(--toolbar);border-radius:6px;box-shadow:0 0 0 1px var(--separator)">${lamps(state)}</div>`;
        const spinner = `<svg width="20" height="20" viewBox="0 0 20 20"><circle cx="10" cy="10" r="7.25" fill="none" stroke="var(--track)" stroke-width="1.5"/><path d="M10 4.75a5.25 5.25 0 0 1 0 10.5z" fill="var(--accent-text)" transform="rotate(30 10 10)"/></svg>`;
        const listRow = (cls, style, name) => `<div class="row" style="height:28px;border-radius:6px;padding:0 10px;gap:9px;${style}">${fileIcon('text', 18)}<span class="grow">${name}</span><span class="cap" style="opacity:.8">18 KB</span></div>`;
        return `<div style="position:absolute;inset:0;background:var(--window);padding:22px 28px;display:grid;grid-template-columns:1fr 1fr 1fr;gap:0 32px"><div>
          ${cell('Button: normal, hover, pressed, focus, disabled', btn('Open'), btn('Open', 'hover'), btn('Open', 'press'), btn('Open', 'focus'), btn('Open', 'dis'))}
          ${cell('Primary', btn('Save', 'primary'), btn('Save', 'primary hover'), btn('Save', 'primary press'), btn('Save', 'primary focus'), btn('Save', 'dis'))}
          ${cell('Destructive, flat, with symbol, pop-up', btn('Erase', 'danger'), btn('Learn more', 'flat'), btn(sym('plus') + 'Add'), btn('By name' + sym('chevron-up-down', 14, 'margin-right:-6px;color:var(--text-secondary)')))}
          ${cell('Text field: empty, focus, error, disabled', field('', '<span class="ph">Name</span>'), field('lit', 'Olena<div class="caret" style="margin-left:-6px"></div>'), field('bad', 'a/b'), field('dis', 'Locked'))}
          ${cell('Check box: off, on, mixed, focus, disabled', box(''), box('on', sym('check')), box('on', sym('minus')), box('on focus', sym('check')), box('dis'), box('dis', sym('check')))}
          ${cell('Radio: off, on, focus, disabled', box('round'), box('round on'), box('round on focus'), box('round dis'))}
          ${cell('Switch: off, on, focus, disabled', '<div class="switch"></div>', '<div class="switch on"></div>', '<div class="switch on focus"></div>', '<div class="switch on dis"></div>')}
          ${cell('Slider: normal, focus', slider('', 40), `<div style="position:relative">${slider('', 65)}<div class="focus" style="position:absolute;left:70px;top:2px;width:16px;height:16px;border-radius:8px"></div></div>`)}
          ${cell('Progress, indeterminate', '<div class="bar" style="width:140px"><i style="width:62%"></i></div>', '<div class="bar" style="width:140px"><i style="width:34%;margin-left:40%"></i></div>', spinner)}
        </div><div>
          ${cell('Segmented control', '<div class="seg"><div class="on">Day</div><div>Week</div><div>Month</div></div>', `<div class="seg icons"><div class="on">${sym('view-icons')}</div><div>${sym('view-list')}</div></div>`)}
          ${cell('Tabs (documents)', `<div class="row" style="background:var(--track);border-radius:8px;padding:2px;width:100%"><div class="row grow m" style="height:26px;border-radius:6px;background:var(--segment);padding:0 8px;gap:6px">${sym('close', 12, 'color:var(--text-tertiary)')}<span class="grow" style="text-align:center">scheduler.c</span></div><div class="row grow sec" style="height:26px;padding:0 8px"><span class="grow" style="text-align:center">main.c</span></div><div class="tool" style="height:26px">${sym('plus', 14)}</div></div>`)}
          <div style="margin-bottom:15px"><div class="cap ter" style="margin-bottom:7px">List row: normal, hover, selected, selected without focus</div><div style="background:var(--content);border-radius:10px;box-shadow:0 0 0 1px var(--separator);padding:4px">${listRow('', '', 'Roadmap.txt')}${listRow('', 'background:var(--hover)', 'Changelog.txt')}${listRow('', 'background:var(--accent);color:var(--on-accent)', 'Architecture.txt')}${listRow('', 'background:var(--selection-inactive)', 'Licence.txt')}</div></div>
          ${cell('Tool button: normal, hover, pressed, on, disabled', `<div class="tool">${sym('copy')}</div>`, `<div class="tool hover">${sym('copy')}</div>`, `<div class="tool" style="background:var(--pressed)">${sym('copy')}</div>`, `<div class="tool" style="background:var(--track);color:var(--accent-text)">${sym('copy')}</div>`, `<div class="tool off">${sym('copy')}</div>`)}
          ${cell('Window buttons: active, close, minimise, maximise under the pointer, inactive', bar('rest'), bar('hover0'), bar('hover1'), bar('hover2'), bar('inactive'))}
          ${cell('Scroll bar: resting, under the pointer', '<div style="width:16px;height:60px;position:relative"><div style="position:absolute;right:3px;top:4px;width:6px;height:34px;border-radius:3px;background:var(--text-tertiary);opacity:.55"></div></div>', '<div style="width:16px;height:60px;position:relative;background:var(--hover);border-radius:8px"><div style="position:absolute;right:3px;top:4px;width:10px;height:34px;border-radius:5px;background:var(--text-secondary);opacity:.8"></div></div>')}
          ${cell('Badge, tool tip', '<div class="badge">3</div>', '<div class="badge">12</div>', '<div class="tip" style="position:static">New folder</div>', `<div class="tip" style="position:static">Copy <span style="opacity:.7;margin-left:6px">Ctrl+C</span></div>`)}
        </div><div>
          <div style="margin-bottom:15px"><div class="cap ter" style="margin-bottom:9px">Type</div><div style="font:600 28px/34px Inter;letter-spacing:-.5px">Display 28/34</div><div style="font:600 20px/26px Inter;letter-spacing:-.2px;margin-top:5px">Title 20/26</div><div style="font:600 15px/20px Inter;margin-top:6px">Headline 15/20 Заголовок</div><div style="margin-top:6px" class="b">Body strong 13/18 semibold</div><div style="margin-top:3px">Body 13/18: світло як матеріал, 0123456789</div><div class="cap sec" style="margin-top:4px">Caption 11/14: 12 items, 389 MB free</div><div class="mono" style="margin-top:5px">Mono 13/18 → if (x != 0) { }</div></div>
          <div style="margin-bottom:15px"><div class="cap ter" style="margin-bottom:7px">Alert</div><div style="border-radius:12px;background:var(--window);box-shadow:0 0 0 1px var(--edge),inset 0 0 0 1px var(--lit),var(--sh-back);padding:18px"><div class="row" style="gap:14px;align-items:flex-start">${appIcon('trash-full', 44)}<div><div class="b">Empty the trash?</div><div class="sec" style="margin-top:3px">14 items will be erased. This cannot be undone.</div></div></div><div class="row" style="gap:8px;justify-content:flex-end;margin-top:16px">${btn('Cancel')}${btn('Empty trash', 'danger')}</div></div></div>
          ${cell('Status', `<div class="row" style="gap:6px;color:var(--success)">${sym('check-circle')}Saved</div>`, `<div class="row" style="gap:6px;color:var(--warning)">${sym('warning')}Low space</div>`, `<div class="row" style="gap:6px;color:var(--danger)">${sym('error')}Failed</div>`)}
          ${cell('Accents', ...ACCENTS.map(a => `<div class="accent-${a}" style="text-align:center"><div class="swatch" style="border-radius:7px;width:30px;height:28px">${sym('check', 14)}</div><div class="cap" style="color:var(--accent-text);font-size:9px;margin-top:3px">${a}</div></div>`))}
          <div class="cap ter" style="margin-bottom:7px">Neutral surfaces</div><div class="row" style="border-radius:8px;overflow:hidden;box-shadow:0 0 0 1px var(--separator-strong)">${['window', 'content', 'content-alt', 'sidebar', 'toolbar', 'control', 'menu'].map(n => `<div class="grow cap ter" style="height:34px;background:var(--${n});font-size:9px;padding:20px 3px 0">${n}</div>`).join('')}</div>
        </div></div>`;
    },
    control: () => {
        const toggle = (icon, title, sub, on) => `<div class="tile row" style="gap:10px;padding:10px"><div class="lamp ${on ? 'on' : ''}">${sym(icon)}</div><div><div class="m">${title}</div><div class="cap ter">${sub}</div></div></div>`;
        const note = (icon, app, time, title, text, extra = '') => `<div class="panel" style="position:relative;border-radius:14px;padding:12px 14px;margin-bottom:10px;display:flex;gap:11px;box-shadow:0 0 0 1px var(--edge),inset 0 0 0 1px var(--lit),var(--sh-menu)">${appIcon(icon, 36)}<div class="grow" style="min-width:0"><div class="row cap ter"><span class="grow">${app}</span>${time}</div><div class="b" style="margin-top:1px">${title}</div><div class="sec">${text}</div>${extra}</div></div>`;
        return menubar('Files', FILE_MENUS, 'cc') + filesWindow(true, 60, 110, 780, 520) + `
        <div style="position:absolute;left:560px;top:40px;width:336px;z-index:7">${note('screenshot', 'Screenshot', 'now', 'Screenshot saved', 'Pictures/Screenshot 10.24.png', `<div class="row" style="gap:8px;margin-top:10px"><div class="btn">Open</div><div class="btn">Show in Files</div></div>`)}${note('appcenter', 'App Center', '10:08', 'Two updates are ready', 'Terminal 1.3 and Photos 0.9')}</div>
        <div class="panel" style="right:10px;top:36px;width:340px;padding:12px">
          <div style="display:grid;grid-template-columns:1fr 1fr;gap:10px;margin-bottom:10px">${toggle('ethernet', 'Network', 'Ethernet', true)}${toggle('do-not-disturb', 'Quiet', 'Off', false)}${toggle(theme === 'dark' ? 'moon' : 'sun', 'Dark mode', theme === 'dark' ? 'On' : 'Off', theme === 'dark')}${toggle('screenshot', 'Screenshot', 'Area, window', false)}</div>
          <div class="tile" style="margin-bottom:10px"><div class="row" style="margin-bottom:6px"><span class="m grow">Sound</span><span class="cap ter">64%</span></div><div class="row" style="gap:10px">${sym('volume-1', 16, 'color:var(--text-secondary)')}<div class="slider"><i style="width:64%"></i><b style="left:64%"></b></div>${sym('volume-3', 16, 'color:var(--text-secondary)')}</div></div>
          <div class="tile" style="margin-bottom:10px;display:grid;grid-template-columns:1fr 1fr;gap:14px">${[['Processor', '12%', 12], ['Memory', '212 of 512 MB', 41]].map(b => `<div><div class="row cap" style="margin-bottom:7px"><span class="grow m">${b[0]}</span><span class="ter">${b[1]}</span></div><div class="bar"><i style="width:${b[2]}%"></i></div></div>`).join('')}</div>
          <div class="row" style="gap:10px;padding:2px 4px"><svg width="28" height="28" viewBox="0 0 64 64"><circle cx="32" cy="32" r="32" style="fill:var(--accent)"/><path d="M1.5 42a62 62 0 0 1 61 0A32 32 0 0 1 1.5 42z" fill="#000" fill-opacity=".2"/><text x="32" y="41" text-anchor="middle" font-size="24" font-weight="600" fill="#fff" font-family="Inter">OK</text></svg><span class="m grow">Olena Kovalenko</span><div class="tool">${sym('gear', 18)}</div><div class="tool">${sym('lock', 18)}</div><div class="tool">${sym('power', 18)}</div></div></div>` + dock(['settings', 'terminal'], 'files', 'photos');
    },
};

// smooth=1 removes the film grain of the wallpaper, which PNG files cannot compress.
const picture = `<div style="position:absolute;inset:-8px;background:url(${DIST}Wallpapers/${wall}.jpg) center/1280px 800px;${q.get('smooth') ? 'filter:blur(1.2px)' : ''}"></div>`;
if (scenes[scene]) document.body.innerHTML = picture + scenes[scene]();
