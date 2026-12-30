plugin({
  name: "Smooth",
  description: "Averages each pixel with its neighbours to reduce noise.",
  parameters: { radius: { label: "Radius (pixels)", value: 1, min: 1, max: 5 } },
  run(series, p) {
    const w = series.width, h = series.height, r = Math.round(p.radius);
    // Rows first, then columns, with a running sum.
    const pass = (from, to, lines, length, step, next) => {
      for (let line = 0; line < lines; line++) {
        const at = i => from[line * next + Math.min(length - 1, Math.max(0, i)) * step];
        let sum = 0;
        for (let i = -r; i <= r; i++) sum += at(i);
        for (let i = 0; i < length; i++) {
          to[line * next + i * step] = sum / (2 * r + 1);
          sum += at(i + r + 1) - at(i - r);
        }
      }
    };
    const half = new Float32Array(w * h), done = new Float32Array(w * h);
    for (let i = 0; i < series.count; i++) {
      pass(series.pixels(i), half, h, w, 1, w);
      pass(half, done, w, h, w, 1);
      series.setPixels(i, done);
    }
    print(`Smoothed ${series.count} images.`);
  }
});
