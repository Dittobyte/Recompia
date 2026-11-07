// Live sky: the island art follows the PC's clock. Six keyframes over the day blend smoothly (re-set every minute, CSS eases
// the step); the season is a fixed adjustment picked by month (northern hemisphere), so it switches hard. Only the art changes:
// buttons and text keep the Sunrise colours, so readability (colour blindness included) is the same at any hour.
// Preview: ?hour=17.5&month=10 in the dev server.

// hour (0-24), art filter (sepia, saturate, hue-rotate deg, brightness) and a tint laid over the art (r, g, b, alpha)
const KEYS = [
  { h: 0, f: [0, 0.7, -40, 0.42], t: [18, 26, 70, 0.4] },       // night
  { h: 4.5, f: [0, 0.7, -40, 0.42], t: [18, 26, 70, 0.4] },     // night, until dawn
  { h: 6, f: [0.2, 1.1, -20, 0.78], t: [255, 150, 175, 0.16] }, // dawn
  { h: 9, f: [0.1, 0.95, -60, 1.08], t: [190, 225, 255, 0.12] },// morning
  { h: 13, f: [0.05, 1, -70, 1.18], t: [255, 252, 230, 0.1] },  // noon
  { h: 17, f: [0.85, 2.4, -12, 1.04], t: [255, 185, 80, 0.1] }, // golden hour
  { h: 19.5, f: [0, 1, 0, 0.9], t: [130, 60, 150, 0.12] },      // dusk (the art as painted)
  { h: 21.5, f: [0, 0.7, -40, 0.42], t: [18, 26, 70, 0.4] },    // night
  { h: 24, f: [0, 0.7, -40, 0.42], t: [18, 26, 70, 0.4] },
];

// [sepia +, saturate x, brightness x, tint mixed in (r, g, b, weight), tint alpha +]. No hue shift: one fixed shift would push
// some hour of the day toward green; the tint layer carries the season's colour at every hour.
const SEASONS = {
  winter: [0, 0.72, 1.05, [225, 238, 255, 0.5], 0.06],
  spring: [0, 1.08, 1.02, [255, 185, 215, 0.45], 0.06],
  summer: [0, 1.18, 1.05, [255, 240, 190, 0.3], 0.03],
  autumn: [0.2, 1.1, 1, [255, 135, 50, 0.6], 0.12],
};
export const seasonOf = (month) => ['winter', 'winter', 'spring', 'spring', 'spring', 'summer', 'summer', 'summer', 'autumn', 'autumn', 'autumn', 'winter'][month];

const lerp = (a, b, k) => a + (b - a) * k;

/** The art filter and tint for an hour of the day (fractional) and a month (0-11). */
export function skyAt(hour, month) {
  let i = KEYS.findIndex((k) => k.h > hour) - 1;
  if (i < 0) i = KEYS.length - 2;
  const a = KEYS[i], b = KEYS[i + 1];
  const k = (hour - a.h) / (b.h - a.h || 1);
  const f = a.f.map((v, j) => lerp(v, b.f[j], k));
  const t = a.t.map((v, j) => lerp(v, b.t[j], k));
  const [sep, sat, bri, mix, alpha] = SEASONS[seasonOf(month)];
  const tint = t.slice(0, 3).map((v, j) => Math.round(lerp(v, mix[j], mix[3])));
  return {
    filter: `sepia(${Math.min(1, f[0] + sep).toFixed(3)}) saturate(${(f[1] * sat).toFixed(3)}) hue-rotate(${f[2].toFixed(1)}deg) brightness(${(f[3] * bri).toFixed(3)})`,
    tint: `rgba(${tint.join(', ')}, ${Math.min(0.6, t[3] + alpha).toFixed(3)})`,
  };
}

let timer = 0;

function now() {
  const q = new URLSearchParams(location.search);
  const d = new Date();
  const hour = q.has('hour') ? Number(q.get('hour')) : d.getHours() + d.getMinutes() / 60;
  const month = q.has('month') ? Number(q.get('month')) - 1 : d.getMonth();
  return { hour, month };
}

function paint() {
  const { hour, month } = now();
  const s = skyAt(hour, month);
  const root = document.documentElement.style;
  root.setProperty('--art-filter', s.filter);
  root.setProperty('--sky-tint', s.tint);
}

/** Starts or stops the live sky. Off: the theme's own art colours come back. */
export function liveSky(on) {
  clearInterval(timer);
  const root = document.documentElement.style;
  if (!on) {
    root.removeProperty('--art-filter');
    root.removeProperty('--sky-tint');
    delete document.documentElement.dataset.skyEase;
    return;
  }
  delete document.documentElement.dataset.skyEase;
  paint();
  requestAnimationFrame(() => requestAnimationFrame(() => { document.documentElement.dataset.skyEase = ''; }));
  timer = setInterval(paint, 60_000);
}
