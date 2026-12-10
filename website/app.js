// The newest version and the App Store's apps, read live; the page works without either.
const R = 'https://api.github.com/repos/ravensclawx/wup-homebrew/releases/latest', C = 'https://ravensclawx.github.io/wup-homebrew-apps/v2/';
const v = document.querySelector('[data-version]');
if (v) fetch(R).then(r => r.ok ? r.json() : 0).then(j => { if (j && j.tag_name) v.textContent = ' ' + j.tag_name.replace(/^v/, ''); }).catch(() => {});
const box = document.querySelector('[data-apps]');
if (box) {
  const tile = (title, text, icon) => { const d = document.createElement('div'); d.className = 'tile'; const letter = () => { const i = document.createElement('i'); i.textContent = title[0]; return i; };
    let pic = letter(); if (icon) { pic = new Image(); pic.alt = ''; pic.onerror = () => pic.replaceWith(letter()); pic.src = icon; }
    const t = document.createElement('div'), h = document.createElement('h3'), p = document.createElement('p'); h.textContent = title; p.textContent = text; t.append(h, p); d.append(pic, t); box.append(d); };
  fetch(C + 'repo.json').then(r => r.json()).then(j => j.packages.sort((a, b) => a.title.localeCompare(b.title)).forEach(a => tile(a.title, a.description, C + 'packages/' + a.name + '/icon.png')))
    .catch(() => { box.innerHTML = '<p>The app list is in the App Store on your GamePad.</p>'; });
}
