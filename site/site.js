const waves = document.querySelector('#waves');
for (let i = 0; i < 44; i++) {
  const path = document.createElementNS(waves.namespaceURI, 'path');
  const y = i * 6;
  path.setAttribute('d', `M-20 ${130+y} C340 ${180+y*1.6} 380 ${710-y} 790 410 S1240 ${410+y} 1620 ${75+y}`);
  path.setAttribute('fill', 'none');
  path.setAttribute('stroke', 'url(#spectrum)');
  path.setAttribute('opacity', .16 + .46 * Math.sin(Math.PI * i / 44));
  waves.append(path);
}

const screenDemo = document.querySelector('.screen video');
const pause = document.querySelector('#pause');
const motion = matchMedia('(prefers-reduced-motion: reduce)');
let auto = !motion.matches;
function updateDemo() {
  const playing = !screenDemo.paused;
  pause.setAttribute('aria-label', playing ? 'Pause seat demo' : 'Play seat demo');
  pause.querySelector('svg').innerHTML = playing
    ? '<path fill="currentColor" d="M6 5h4v14H6zm8 0h4v14h-4z"/>'
    : '<use href="#play"/>';
}
screenDemo.onplaying = () => {
  screenDemo.parentElement.classList.add('playing');
  updateDemo();
};
screenDemo.onpause = updateDemo;
screenDemo.onerror = () => { pause.hidden = true; };
pause.onclick = () => {
  auto = screenDemo.paused;
  if (auto) screenDemo.play().catch(updateDemo);
  else screenDemo.pause();
};
const dialog = document.querySelector('dialog');
let visible = false;
function syncDemo() {
  if (visible && auto && !dialog.open && !document.hidden) screenDemo.play().catch(updateDemo);
  else screenDemo.pause();
}
new IntersectionObserver(([entry]) => {
  visible = entry.isIntersecting;
  syncDemo();
}).observe(screenDemo);
document.addEventListener('visibilitychange', syncDemo);
motion.addEventListener('change', () => { auto = !motion.matches; syncDemo(); });

const example = document.querySelector('#example');
const modes = document.querySelectorAll('[data-mode]');
for (const mode of modes) {
  mode.onclick = () => {
    for (const other of modes) other.setAttribute('aria-pressed', other === mode);
    const name = mode.querySelector('strong').textContent;
    example.href = 'media/features/' + mode.dataset.mode + '.mp4';
    example.dataset.video = name + ' mode';
    example.querySelector('img').src = 'screenshots/' + mode.dataset.image + '.png';
    example.querySelector('img').alt = example.dataset.video;
    example.querySelector('.button span').textContent = 'Watch ' + name;
  };
}

const player = dialog.querySelector('video');
const chapters = document.querySelector('#chapters');
chapters.onchange = () => {
  if (chapters.value === '') return;
  player.currentTime = Number(chapters.value);
  chapters.value = '';
  player.play().catch(() => {});
};
for (const link of document.querySelectorAll('[data-video]')) {
  link.onclick = event => {
    if (event.ctrlKey || event.metaKey || event.shiftKey || event.altKey || !dialog.showModal) return;
    event.preventDefault();
    dialog.querySelector('h3').textContent = link.dataset.video;
    chapters.hidden = !link.hasAttribute('data-tour');
    player.src = link.href;
    dialog.showModal();
    syncDemo();
    player.play().catch(() => {});
  };
}
dialog.querySelector('button').onclick = () => dialog.close();
dialog.onclick = e => { if (e.target === dialog) dialog.close(); };
dialog.onclose = () => {
  if (dialog.open) return;
  player.removeAttribute('src');
  player.load();
  syncDemo();
};

const copy = document.querySelector('#copy');
copy.onclick = async () => {
  const code = document.querySelector('code');
  try {
    await navigator.clipboard.writeText(code.textContent);
    copy.textContent = 'Copied ✓';
  } catch {
    window.getSelection().selectAllChildren(code);
    copy.textContent = 'Selected for copying';
  }
  setTimeout(() => { copy.textContent = 'Copy commands'; }, 2400);
};
