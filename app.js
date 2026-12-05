(() => {
  const TYPE_META = {
    wsz: {
      badge: '.WSZ',
      badgeClass: 'badge-wsz',
      label: 'Winamp Skin (.wsz)',
      steps: [
        'Copy the downloaded .wsz file directly into the themes folder below (no unzip needed).',
        'Open PocketAmp on your PSP, press Triangle → THEME, and pick your skin.'
      ]
    },
    json: {
      badge: '.JSON',
      badgeClass: 'badge-json',
      label: 'JSON Theme',
      steps: [
        'Unzip the downloaded archive so its theme folder sits inside the themes directory below.',
        'Open PocketAmp on your PSP, press Triangle → THEME, and select it.'
      ]
    },
    wallpaper: {
      badge: 'WALLPAPER',
      badgeClass: 'badge-wallpaper',
      label: 'Wallpaper (480×272)',
      steps: [
        'Copy the downloaded .png image into the wallpapers folder below.',
        'Open PocketAmp on your PSP, press Triangle → WALLPAPER, and pick it.'
      ]
    }
  };

  const state = {
    items: [],
    query: '',
    type: 'all',
    tag: null,
    activeItem: null,
    activeSlides: [],
    slideIndex: 0
  };

  const els = {
    grid: document.getElementById('catalog-grid'),
    emptyState: document.getElementById('empty-state'),
    searchInput: document.getElementById('search-input'),
    resultCount: document.getElementById('result-count'),
    clearBtn: document.getElementById('clear-filters-btn'),
    emptyResetBtn: document.getElementById('empty-reset-btn'),
    typePills: document.getElementById('type-pills'),
    styleTags: document.getElementById('style-tags'),
    modal: document.getElementById('theme-modal'),
    modalClose: document.getElementById('modal-close'),
    modalImg: document.getElementById('modal-img'),
    modalBadge: document.getElementById('modal-badge'),
    modalPrev: document.getElementById('modal-prev'),
    modalNext: document.getElementById('modal-next'),
    modalThumbs: document.getElementById('modal-thumbs'),
    modalTitle: document.getElementById('modal-title'),
    modalAuthor: document.getElementById('modal-author'),
    modalTags: document.getElementById('modal-tags'),
    modalDownload: document.getElementById('modal-download'),
    modalSize: document.getElementById('modal-size'),
    modalSteps: document.getElementById('modal-steps'),
    modalPath: document.getElementById('modal-path'),
    copyPathBtn: document.getElementById('copy-path-btn')
  };

  function formatSize(kb) {
    if (kb >= 1024) {
      return `${(kb / 1024).toFixed(2)} MB`;
    }
    return `${kb} KB`;
  }

  function updateTypeCounts() {
    const counts = { all: state.items.length, wsz: 0, json: 0, wallpaper: 0 };
    for (const item of state.items) {
      if (counts[item.type] !== undefined) counts[item.type] += 1;
    }
    document.querySelectorAll('[data-count]').forEach((el) => {
      const key = el.dataset.count;
      el.textContent = `(${counts[key] ?? 0})`;
    });
  }

  function getFilteredItems() {
    const q = state.query.trim().toLowerCase();
    return state.items.filter((item) => {
      if (state.type !== 'all' && item.type !== state.type) return false;
      if (state.tag && !(item.tags || []).some((t) => t.toLowerCase() === state.tag.toLowerCase())) {
        return false;
      }
      if (!q) return true;
      const haystack = [
        item.name,
        item.author,
        item.type,
        ...(item.tags || [])
      ]
        .join(' ')
        .toLowerCase();
      return haystack.includes(q);
    });
  }

  function createCard(item) {
    const meta = TYPE_META[item.type] || TYPE_META.wsz;
    const card = document.createElement('article');
    card.className = 'theme-card doodle-border';

    const photoTotal = 1 + (item.extra_previews ? item.extra_previews.length : 0);

    const previewBtn = document.createElement('button');
    previewBtn.type = 'button';
    previewBtn.className = 'card-preview-btn';
    previewBtn.setAttribute('aria-label', `Inspect ${item.name}`);

    const img = document.createElement('img');
    img.src = item.preview;
    img.alt = `${item.name} preview on PSP 480x272 screen`;
    img.loading = 'lazy';
    img.width = 480;
    img.height = 272;
    previewBtn.appendChild(img);

    const badge = document.createElement('span');
    badge.className = `type-badge ${meta.badgeClass}`;
    badge.textContent = meta.badge;
    previewBtn.appendChild(badge);

    if (photoTotal > 1) {
      const countPill = document.createElement('span');
      countPill.className = 'photo-count-pill';
      countPill.textContent = `${photoTotal} photos`;
      previewBtn.appendChild(countPill);
    }

    previewBtn.addEventListener('click', () => openModal(item));

    const body = document.createElement('div');
    body.className = 'card-body';

    const metaBox = document.createElement('div');
    metaBox.className = 'card-meta';

    const titleBtn = document.createElement('button');
    titleBtn.type = 'button';
    titleBtn.className = 'card-title-btn';
    titleBtn.textContent = item.name;
    titleBtn.title = item.name;
    titleBtn.addEventListener('click', () => openModal(item));

    const authorP = document.createElement('p');
    authorP.className = 'card-author';
    authorP.textContent = `by ${item.author} · ${formatSize(item.size_kb)}`;

    metaBox.appendChild(titleBtn);
    metaBox.appendChild(authorP);

    const dlLink = document.createElement('a');
    dlLink.className = 'card-dl-btn';
    dlLink.href = encodeURI(item.download_url);
    dlLink.setAttribute('download', '');
    dlLink.textContent = 'Download';
    dlLink.setAttribute('aria-label', `Download ${item.name} (${formatSize(item.size_kb)})`);

    body.appendChild(metaBox);
    body.appendChild(dlLink);

    card.appendChild(previewBtn);
    card.appendChild(body);
    return card;
  }

  function render() {
    const filtered = getFilteredItems();
    els.grid.innerHTML = '';

    const hasActiveFilter = state.type !== 'all' || state.tag !== null || state.query.trim() !== '';
    els.clearBtn.hidden = !hasActiveFilter;

    if (filtered.length === 0) {
      els.emptyState.hidden = false;
      els.resultCount.textContent = '0 themes shown';
      return;
    }

    els.emptyState.hidden = true;
    els.resultCount.textContent =
      filtered.length === state.items.length
        ? `Showing all ${filtered.length} themes`
        : `Showing ${filtered.length} of ${state.items.length} themes`;

    const frag = document.createDocumentFragment();
    for (const item of filtered) {
      frag.appendChild(createCard(item));
    }
    els.grid.appendChild(frag);
  }

  function resetFilters() {
    state.query = '';
    state.type = 'all';
    state.tag = null;
    els.searchInput.value = '';
    syncFilterButtons();
    render();
  }

  function syncFilterButtons() {
    els.typePills.querySelectorAll('.pill-btn').forEach((btn) => {
      const active = btn.dataset.type === state.type;
      btn.classList.toggle('is-active', active);
      btn.setAttribute('aria-pressed', String(active));
    });
    els.styleTags.querySelectorAll('.tag-btn').forEach((btn) => {
      const active = state.tag !== null && btn.dataset.tag === state.tag;
      btn.classList.toggle('is-active', active);
      btn.setAttribute('aria-pressed', String(active));
    });
  }

  /* ========================================================================
     Detail Modal
     ======================================================================== */

  function renderModalSlide() {
    const slide = state.activeSlides[state.slideIndex];
    if (!slide) return;
    els.modalImg.src = slide.url;
    els.modalImg.alt = `${state.activeItem.name} — ${slide.label}`;

    els.modalThumbs.querySelectorAll('.thumb-btn').forEach((btn, idx) => {
      btn.classList.toggle('is-active', idx === state.slideIndex);
    });
  }

  function openModal(item) {
    const meta = TYPE_META[item.type] || TYPE_META.wsz;
    state.activeItem = item;
    state.activeSlides = [
      { url: item.preview, label: 'PSP Screen (480×272)' },
      ...(item.extra_previews || [])
    ];
    state.slideIndex = 0;

    els.modalBadge.className = `type-badge ${meta.badgeClass}`;
    els.modalBadge.textContent = meta.badge;
    els.modalTitle.textContent = item.name;
    els.modalAuthor.textContent = `by ${item.author} · ${meta.label}`;

    els.modalTags.innerHTML = '';
    for (const tag of item.tags || []) {
      const chip = document.createElement('span');
      chip.className = 'modal-tag-chip';
      chip.textContent = tag;
      els.modalTags.appendChild(chip);
    }

    els.modalDownload.href = encodeURI(item.download_url);
    els.modalDownload.textContent = `Download ${meta.badge.toLowerCase() === 'wallpaper' ? 'PNG' : meta.badge}`;
    els.modalSize.textContent = formatSize(item.size_kb);

    els.modalSteps.innerHTML = '';
    for (const stepText of meta.steps) {
      const li = document.createElement('li');
      li.textContent = stepText;
      els.modalSteps.appendChild(li);
    }
    els.modalPath.textContent = item.install_path;
    els.copyPathBtn.textContent = 'Copy path';

    const hasMultiple = state.activeSlides.length > 1;
    els.modalPrev.hidden = !hasMultiple;
    els.modalNext.hidden = !hasMultiple;
    els.modalThumbs.hidden = !hasMultiple;
    els.modalThumbs.innerHTML = '';

    if (hasMultiple) {
      state.activeSlides.forEach((slide, idx) => {
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'thumb-btn';
        btn.textContent = slide.label;
        btn.addEventListener('click', () => {
          state.slideIndex = idx;
          renderModalSlide();
        });
        els.modalThumbs.appendChild(btn);
      });
    }

    renderModalSlide();
    els.modal.hidden = false;
    document.body.classList.add('modal-open');
    els.modalClose.focus();
  }

  function closeModal() {
    els.modal.hidden = true;
    document.body.classList.remove('modal-open');
    state.activeItem = null;
  }

  /* ========================================================================
     Event Listeners
     ======================================================================== */

  els.searchInput.addEventListener('input', (e) => {
    state.query = e.target.value;
    render();
  });

  els.typePills.addEventListener('click', (e) => {
    const btn = e.target.closest('.pill-btn');
    if (!btn) return;
    state.type = btn.dataset.type;
    syncFilterButtons();
    render();
  });

  els.styleTags.addEventListener('click', (e) => {
    const btn = e.target.closest('.tag-btn');
    if (!btn) return;
    const chosen = btn.dataset.tag;
    state.tag = state.tag === chosen ? null : chosen;
    syncFilterButtons();
    render();
  });

  els.clearBtn.addEventListener('click', resetFilters);
  els.emptyResetBtn.addEventListener('click', resetFilters);

  els.modalClose.addEventListener('click', closeModal);
  els.modal.addEventListener('click', (e) => {
    if (e.target === els.modal) closeModal();
  });

  els.modalPrev.addEventListener('click', () => {
    if (state.activeSlides.length < 2) return;
    state.slideIndex = (state.slideIndex - 1 + state.activeSlides.length) % state.activeSlides.length;
    renderModalSlide();
  });

  els.modalNext.addEventListener('click', () => {
    if (state.activeSlides.length < 2) return;
    state.slideIndex = (state.slideIndex + 1) % state.activeSlides.length;
    renderModalSlide();
  });

  els.copyPathBtn.addEventListener('click', async () => {
    const pathText = els.modalPath.textContent;
    try {
      await navigator.clipboard.writeText(pathText);
      els.copyPathBtn.textContent = 'Copied!';
      setTimeout(() => {
        els.copyPathBtn.textContent = 'Copy path';
      }, 1500);
    } catch {
      els.copyPathBtn.textContent = 'Select to copy';
    }
  });

  document.addEventListener('keydown', (e) => {
    if (els.modal.hidden) return;
    if (e.key === 'Escape') {
      closeModal();
    } else if (e.key === 'ArrowLeft' && state.activeSlides.length > 1) {
      els.modalPrev.click();
    } else if (e.key === 'ArrowRight' && state.activeSlides.length > 1) {
      els.modalNext.click();
    }
  });

  /* ========================================================================
     Boot
     ======================================================================== */

  async function init() {
    try {
      const res = await fetch('catalog.json');
      if (!res.ok) throw new Error(`HTTP ${res.status}`);
      state.items = await res.json();
      updateTypeCounts();
      syncFilterButtons();
      render();
    } catch (err) {
      els.resultCount.textContent = 'Could not load catalog.json';
      console.error('Failed to load catalog.json:', err);
    }
  }

  init();
})();
