plugin({
  name: "Volume by Value",
  description: "Measures the volume of all pixels between two values, in HU for CT.",
  parameters: {
    low: { label: "Lowest value", value: 300, min: -5000, max: 50000 },
    high: { label: "Highest value", value: 3000, min: -5000, max: 50000 }
  },
  run(series, p) {
    let count = 0, sum = 0;
    for (let i = 0; i < series.count; i++) {
      for (const v of series.pixels(i)) {
        if (v >= p.low && v <= p.high) { count++; sum += v; }
      }
    }
    const [x, y, z] = series.spacing;
    print(`Volume: ${(count * x * y * z / 1000).toFixed(1)} ml`);
    print(`Pixels: ${count}`);
    if (count) print(`Mean value: ${(sum / count).toFixed(1)}`);
  }
});
