// The hero's talk button: green while held, then *ECHOTEST* plays it back in red.
const ptt = document.getElementById('ptt');
const label = ptt.querySelector('.ptt-label');
const who = document.getElementById('ptt-help');
let timer;

function set(state, text, status) {
  ptt.dataset.state = state;
  label.textContent = text;
  who.textContent = status;
}

function press(e) {
  if (e.type === 'keydown' && (e.repeat || (e.key !== ' ' && e.key !== 'Enter'))) return;
  e.preventDefault();
  if (ptt.dataset.state !== 'idle') return;
  clearTimeout(timer);
  set('talking', 'Talking', 'You are transmitting');
}

function release(e) {
  if (e.type === 'keyup' && e.key !== ' ' && e.key !== 'Enter') return;
  if (ptt.dataset.state !== 'talking') return;
  // Let go and ECHOTEST plays your audio back, showing the red "receiving" state.
  set('busy', '*ECHOTEST*', '*ECHOTEST* is playing you back');
  timer = setTimeout(() => set('idle', 'Hold to talk', 'Connected'), 1800);
}

ptt.addEventListener('pointerdown', press);
ptt.addEventListener('keydown', press);
for (const ev of ['pointerup', 'pointercancel', 'pointerleave', 'keyup', 'blur']) ptt.addEventListener(ev, release);
ptt.addEventListener('contextmenu', e => e.preventDefault());
