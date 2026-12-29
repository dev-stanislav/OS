// The offscreen WebView can reject an HTML fullscreen request even for a
// direct click. In that case expand the site's own player inside the tab.
// This code never moves the video, changes its source or talks to the host.
(() => {
    if (window !== top || location.origin !== 'https://www.youtube.com') return;

    let expanded;
    function restore() {
        if (!expanded) return;
        const {player, style} = expanded;
        expanded = null;
        if (player.matches(':popover-open')) player.hidePopover();
        player.removeAttribute('popover');
        player.removeAttribute('data-ripple-expanded');
        style.remove();
        window.dispatchEvent(new Event('resize'));
    }

    document.addEventListener('fullscreenerror', event => {
        if (!event.isTrusted || document.fullscreenElement) return;
        if (expanded) return restore();
        // requestFullscreen consumes the transient activation even on
        // failure. Only handle browser events following a user gesture.
        if (!navigator.userActivation.hasBeenActive || location.pathname !== '/watch') return;
        const player = document.getElementById('movie_player');
        if (!player?.showPopover || player.hasAttribute('popover') || !player.querySelector('video')) return;

        const style = document.createElement('style');
        style.textContent =
            ':root:has(#movie_player[data-ripple-expanded]:popover-open) {overflow:hidden!important}' +
            '#movie_player[data-ripple-expanded]:popover-open {' +
            'position:fixed!important;inset:0!important;margin:0!important;box-sizing:border-box;' +
            'width:100vw!important;height:100vh!important;max-width:none!important;max-height:none!important;' +
            'border:0;padding:0;background:black;overflow:hidden;color:white}' +
            '#movie_player[data-ripple-expanded] .html5-video-container {' +
            'position:absolute!important;inset:0!important;width:100%!important;height:100%!important}' +
            '#movie_player[data-ripple-expanded] video.html5-main-video {' +
            'inset:0!important;width:100vw!important;height:100vh!important;object-fit:contain!important}';
        document.head.appendChild(style);
        expanded = {player, style};
        try {
            player.setAttribute('data-ripple-expanded', '');
            player.setAttribute('popover', 'manual');
            player.showPopover();
            window.dispatchEvent(new Event('resize'));
        } catch {
            restore();
        }
    }, true);
    document.addEventListener('keydown', event => {
        if (expanded && event.key === 'Escape') {
            event.preventDefault();
            event.stopPropagation();
            restore();
        }
    }, true);
    document.addEventListener('fullscreenchange', restore, true);
    document.addEventListener('yt-navigate-start', restore, true);
    window.addEventListener('pagehide', restore);
})();
