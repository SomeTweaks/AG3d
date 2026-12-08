# WEBSITE v22 — Link plan for `index.html`

Scope: the lead edits `Website/index.html`. This note only records suggested
links and insertion points. No existing page is changed by this task.

## New standalone pages

All pages are in `F:\AG3D\AG3dC++\Website\`, standalone HTML, Ukrainian,
same inline visual style as `index.html`, and require no external assets. The
`<style>` block is copied verbatim from `index.html`.

| Page | Purpose |
| --- | --- |
| `features.html` | Full feature overview: procedural city/roads/buildings; water/sand sim; atmosphere/weather; ReHuman characters; deterministic core; D3D12 SM5.0 renderer; editor with ImGui. |
| `roadmap.html` | v22 status, completed work, work in progress, next steps; 33.3ms/30FPS Series S budget; 16.6 ms / 60 FPS Series X; contracts. |
| `tech.html` | Technical architecture: C++20; D3D12; SM5.0; renderer; deterministic core; PCG; physics; ReHuman; editor; streaming; serialization. |

Relative links from `Website/index.html` should use `href="features.html"`,
`href="roadmap.html"`, `href="tech.html"`. Inside the new pages, links back to
`href="index.html"` are already present, and cross-links among the three new
pages are already present.

## Suggested `index.html` edits for the lead

### 1. Header navigation

Current block in `index.html`:

```html
<nav class="nav-links">
  <a href="#features">Технології</a>
  <a href="#roadmap">Статус розробки</a>
</nav>
```

Recommended replacement:

```html
<nav class="nav-links">
  <a href="#features">Технології</a>
  <a href="features.html">Можливості</a>
  <a href="roadmap.html">Статус розробки</a>
  <a href="tech.html">Технічні деталі</a>
</nav>
```

Minimal version (keep in-page anchors, append new pages):

```html
<nav class="nav-links">
  <a href="#features">Технології</a>
  <a href="#roadmap">Статус розробки</a>
  <a href="features.html">Можливості</a>
  <a href="tech.html">Технічні деталі</a>
</nav>
```

If `roadmap.html` replaces the in-page `#roadmap` target in navigation, point
`Статус розробки` at `href="roadmap.html"` instead of `href="#roadmap"`.

### 2. Hero calls to action

Current block in `index.html`:

```html
<div class="cta-group">
  <a href="#features" class="btn-primary">Огляд систем рушія</a>
  <a href="#roadmap" class="btn-secondary">Етапи розробки</a>
</div>
```

Recommended replacement keeping existing in-page links and adding a new page:

```html
<div class="cta-group">
  <a href="features.html" class="btn-primary">Огляд систем рушія</a>
  <a href="roadmap.html" class="btn-secondary">Етапи розробки</a>
  <a href="tech.html" class="btn-secondary">Технічні деталі</a>
</div>
```

Conservative replacement changing only the second link target:

```html
<div class="cta-group">
  <a href="#features" class="btn-primary">Огляд систем рушія</a>
  <a href="roadmap.html" class="btn-secondary">Етапи розробки</a>
</div>
```

### 3. Features section trailing link

At the end of `<section id="features">`, before `</section>`, insert:

```html
<p class="section-subtitle" style="margin-top: 32px; margin-bottom: 0;">
  <a href="features.html" style="color: var(--text);">Повний огляд можливостей →</a>
</p>
```

### 4. Roadmap / status section trailing link

At the end of `<section id="roadmap">`, before `</section>`, insert:

```html
<p class="section-subtitle" style="margin-top: 32px; margin-bottom: 0;">
  <a href="roadmap.html" style="color: var(--text);">Повний статус розробки →</a>
  <a href="tech.html" style="color: var(--text); margin-left: 16px;">Технічні деталі →</a>
</p>
```

Note: in current `index.html`, `<section id="roadmap">` contains the Native
C++20 Engine API snippet. The new `roadmap.html` page holds the expanded status
and stage breakdown.

### 5. Footer links (optional)

Current footer contains copyright text. Suggested insertion inside `<footer>`:

```html
<p style="margin-top: 12px;">
  <a href="features.html" style="color: var(--muted); text-decoration: none;">Можливості</a> ·
  <a href="roadmap.html" style="color: var(--muted); text-decoration: none;">Статус розробки</a> ·
  <a href="tech.html" style="color: var(--muted); text-decoration: none;">Технічні деталі</a>
</p>
```

## Verification

Created pages were checked with Python `html.parser`: parse OK; `<style>`
content identical to `index.html`; no external assets; no prohibited mentions;
standalone rendering needs no network. Created files:

- `Website/features.html`
- `Website/roadmap.html`
- `Website/tech.html`
- `docs/WEBSITE_v22.md` (this note; `index.html` untouched)
