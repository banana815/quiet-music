(() => {
  'use strict';

  // Never style Apple authentication frames or pages outside the music player.
  if (window.top !== window || location.hostname !== 'music.apple.com' ||
      window.__quietMusicMinimal) return;
  window.__quietMusicMinimal = true;

  const css = `
    /* Hide the images themselves, not their surrounding playback hit targets. */
    .artwork-component,
    [data-testid="artwork-component"],
    .artwork__radiosity, .artwork__main, .artwork__contrast-gradient,
    .artwork__sheen-overlay, .artwork__refraction-stroke, .artwork__base-stroke,
    .top-search-lockup__artwork,
    [data-quiet-music-hidden="true"],
    .vertical-video,
    a[href*="/music-video/"],
    .navigation__native-cta, .tracklist-footer__native-cta-wrapper,
    .navigation-item__home, .navigation-item__new, .navigation-item__radio {
      display: none !important;
    }

    .quiet-music-empty .desktop-search-page .section-brick-lockup {
      display: none !important;
    }
    #quiet-music-welcome { display: none; }
    .quiet-music-empty #quiet-music-welcome {
      display: block; padding: 92px 32px; text-align: center;
      color: var(--systemPrimary, #222);
    }
    #quiet-music-welcome h1 {
      margin: 0 0 20px; font-size: 30px; font-weight: 650; letter-spacing: -.6px;
    }
    #quiet-music-welcome p { margin: 12px 0; font-size: 17px; }
    #quiet-music-welcome small { color: var(--systemSecondary, #666); font-size: 13px; }
    /* Only hide subscription promotion when an independent account entry exists. */
    .quiet-music-has-account .upsell-banner { display: none !important; }

    /* Audio playback may use <video> internally: never pause or remove it. */
    video, canvas.artwork { visibility: hidden !important; }

    .track-lockup__artwork-wrapper {
      width: 36px !important; height: 36px !important;
      min-width: 36px !important; flex-shrink: 0 !important;
      background: transparent !important; box-shadow: none !important;
    }
    .track-lockup__play-button-wrapper {
      opacity: 1 !important; visibility: visible !important;
      display: flex !important; align-items: center; justify-content: center;
      width: 100% !important; height: 100% !important;
      position: absolute !important; inset: 0 !important;
    }
    .track-lockup__play-button-wrapper button {
      opacity: 1 !important; visibility: visible !important;
    }

    /* Album/playlist cards remain navigable, with a small play area. */
    .product-lockup__artwork {
      min-height: 38px !important; height: 38px !important;
      background: transparent !important; box-shadow: none !important;
    }
    .product-lockup__artwork::after { display: none !important; }
    .product-lockup__controls {
      opacity: 1 !important; visibility: visible !important;
    }
    .product-lockup__play-button, .product-lockup__context-button {
      opacity: 1 !important; visibility: visible !important;
    }
    .top-search-lockup { min-height: 56px !important; }
    .top-search-lockup__content {
      column-gap: 12px !important;
      grid-template-columns: minmax(0, 1fr) auto !important;
    }
    .top-search-lockup__description { min-width: 0 !important; }

    /* Detail-page artwork is decorative; actions live in separate columns. */
    .container-detail-header > [slot="artwork"] { display: none !important; }
    .container-detail-header {
      grid-template-areas: "headings" "description" "primary-actions" "secondary-actions" !important;
      grid-template-columns: minmax(0, 1fr) !important;
      grid-template-rows: auto !important; row-gap: 12px !important;
      padding-top: 16px !important; min-height: 0 !important;
    }
    .container-detail-header > :not([slot="artwork"]) {
      grid-column: 1 !important;
    }
    .container-detail-header-wrapper { min-height: 0 !important; }
  `;

  const cardSelector = '.vertical-video, .product-lockup, .track-lockup, .top-search-lockup-wrapper';
  const isVideoUrl = value => {
    try {
      const url = new URL(value, location.href);
      return url.hostname === 'music.apple.com' && /\/music-videos?(?:\/|$)/i.test(url.pathname);
    } catch { return false; }
  };
  const setHidden = (element, hidden) => {
    if (hidden) {
      if (element.dataset.quietMusicHidden !== 'true') element.dataset.quietMusicHidden = 'true';
    } else if (element.dataset.quietMusicHidden) {
      delete element.dataset.quietMusicHidden;
    }
  };

  function refresh() {
    if (!document.documentElement) return;
    if (!document.getElementById('quiet-music-style')) {
      const style = document.createElement('style');
      style.id = 'quiet-music-style';
      style.textContent = css;
      (document.head || document.documentElement).appendChild(style);
    }

    if (!document.title.startsWith('Quiet Music')) {
      document.title = document.title ? `Quiet Music · ${document.title}` : 'Quiet Music';
    }
    const searchPage = document.querySelector('.desktop-search-page');
    const searchInput = document.querySelector('[data-testid="search-input__text-field"]');
    const emptySearch = !!searchPage && !new URLSearchParams(location.search).get('term') &&
      !(searchInput?.value || '').trim();
    document.documentElement.classList.toggle('quiet-music-empty', emptySearch);
    document.documentElement.classList.toggle('quiet-music-has-account', !!document.querySelector(
      '.auth-button button, .auth-button [data-testid="account-menu-trigger"], .auth-button [role="button"]'));
    if (searchPage && !document.getElementById('quiet-music-welcome')) {
      const welcome = document.createElement('section');
      welcome.id = 'quiet-music-welcome';
      const title = document.createElement('h1');
      title.textContent = 'Quiet Music';
      const prompt = document.createElement('p');
      prompt.textContent = '搜索歌曲，开始聆听';
      const hint = document.createElement('small');
      hint.textContent = '登录 Apple Music 后播放完整歌曲';
      welcome.append(title, prompt, hint);
      const controls = searchPage.querySelector('.search-controls-bar');
      if (controls) controls.after(welcome);
      else searchPage.prepend(welcome);
    }

    // Retain mixed search sections: only suppress actual MV cards within them.
    for (const card of document.querySelectorAll(cardSelector)) {
      const video = card.matches('.vertical-video') ||
        [...card.querySelectorAll('a[href]')].some(link => isVideoUrl(link.href));
      setHidden(card, video);
    }
    for (const section of document.querySelectorAll('[data-testid="section-container"]')) {
      const cards = [...section.querySelectorAll(cardSelector)];
      setHidden(section, cards.length > 0 && cards.every(card => card.dataset.quietMusicHidden === 'true'));
    }

    // Catch direct MV links and client-side routing as well as mouse clicks.
    if (isVideoUrl(location.href)) {
      const region = location.pathname.match(/^\/([a-z]{2})(?:\/|$)/i)?.[1];
      location.replace(region ? `/${region}/search` : '/search');
    }
  }

  let pending = false;
  function scheduleRefresh() {
    if (pending) return;
    pending = true;
    setTimeout(() => { pending = false; refresh(); }, 100);
  }
  document.addEventListener('click', event => {
    const link = event.target instanceof Element ? event.target.closest('a[href]') : null;
    if (link && isVideoUrl(link.href)) {
      event.preventDefault();
      event.stopImmediatePropagation();
    }
  }, true);
  window.addEventListener('popstate', scheduleRefresh);
  document.addEventListener('input', event => {
    if (event.target instanceof Element && event.target.matches('input[type="search"]')) scheduleRefresh();
  });
  new MutationObserver(scheduleRefresh).observe(document, { childList: true, subtree: true });
  refresh();
})();
