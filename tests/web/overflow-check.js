// Run in the page by test_page.py: every element that sticks out of its card (or a page wider
// than the window), as "tag#id.class in card" strings. An empty list means nothing spills out.
() => {
  const out = [];
  const page = document.documentElement;
  if (page.scrollWidth > innerWidth + 1) out.push(`page is ${page.scrollWidth}px wide in ${innerWidth}px`);
  for (const card of document.querySelectorAll('.card, .item, .zone-tile, .banner > div')) {
    if (!card.offsetParent) continue;
    const c = card.getBoundingClientRect();
    for (const el of card.querySelectorAll('*')) {
      if (!el.offsetParent || el.closest('.scroll')) continue;
      const r = el.getBoundingClientRect();
      if (r.width === 0 || r.height === 0) continue;
      if (r.right > c.right + 1 || r.left < c.left - 1) {
        const name = `${el.tagName.toLowerCase()}${el.id ? `#${el.id}` : ''}.${el.className}`;
        out.push(`${name} in ${card.id || card.className}`);
      }
    }
  }
  return out;
}
