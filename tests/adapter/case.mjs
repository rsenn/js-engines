// runtime-neutral test body: the same prebuilt qjs-modules (stk.so, opencv.so) must give the same numbers on QuickJS, Bun and Deno
const r6 = (x) => Math.round(x * 1e6) / 1e6;

export function run({ stk, cv, model }) {
  const out = {};

  const sine = new stk.SineWave();
  out.sine = Array.from({ length: 8 }, () => r6(sine.tick()));

  const m = cv.matFromArray(2, 3, cv.CV_8UC1, [1, 2, 3, 4, 5, 6]);
  out.mat = [m.rows, m.cols, Array.from(m.data)];

  const big = new cv.Mat();
  cv.resize(m, big, new cv.Size(6, 4), 0, 0, cv.INTER_NEAREST);
  out.resize = [big.rows, big.cols, Array.from(big.data)];

  const blur = new cv.Mat();
  cv.GaussianBlur(cv.matFromArray(3, 3, cv.CV_8UC1, [0, 0, 0, 0, 255, 0, 0, 0, 0]), blur, new cv.Size(3, 3), 1);
  out.blur = [Array.from(blur.data), r6(cv.norm(blur))];

  const f = new cv.Mat(2, 2, cv.CV_8UC1, new cv.Scalar(7));
  out.fill = [Array.from(f.data), r6(cv.norm(f))];

  if (model) {      // OpenCV DNN: an ONNX segmentation model (u2netp) on a synthetic image
    const img = new cv.Mat(320, 320, cv.CV_8UC3, new cv.Scalar(40, 90, 160));
    cv.circle(img, new cv.Point(160, 160), 70, new cv.Scalar(230, 230, 230), -1);
    const net = cv.readNetFromONNX(model);
    net.setInput(cv.blobFromImage(img, 1 / 255, new cv.Size(320, 320), new cv.Scalar(0, 0, 0), true, false));
    const f = net.forward().data32F;
    let sum = 0, inside = 0, outside = 0;
    for (let i = 0; i < f.length; i++) sum += f[i];
    for (let y = 150; y < 170; y++) for (let x = 150; x < 170; x++) inside += f[y * 320 + x];
    for (let y = 0; y < 20; y++) for (let x = 0; x < 20; x++) outside += f[y * 320 + x];
    out.dnn = [f.length, r6(sum), r6(inside / 400), r6(outside / 400)];   // salient circle: inside > outside
  }

  try { cv.resize(null, null, null); out.error = 'no error'; } catch (e) { out.error = e instanceof Error ? 'Error' : typeof e; }
  return out;
}
