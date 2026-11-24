/* cv-edges: computer vision on a generated picture, no camera, no window
 *
 *   qjs-sm examples/cv-edges.js [OUT.png]
 *
 * draws a few shapes, blurs, finds the edges with Canny, counts the contours
 * and writes the edge picture
 */
import * as cv from 'opencv';

const img = new cv.Mat(240, 320, cv.CV_8UC1, new cv.Scalar(0));

cv.rectangle(img, new cv.Point(30, 30), new cv.Point(110, 100), new cv.Scalar(255), -1);
cv.circle(img, new cv.Point(200, 80), 40, new cv.Scalar(200), -1);
cv.rectangle(img, new cv.Point(60, 150), new cv.Point(260, 210), new cv.Scalar(120), 3);

const blur = new cv.Mat(), edges = new cv.Mat();
const t0 = Date.now();

cv.GaussianBlur(img, blur, new cv.Size(5, 5), 1.5);
cv.Canny(blur, edges, 50, 150);

console.log('size', edges.cols + 'x' + edges.rows, 'edge pixels', cv.countNonZero(edges), 'norm', cv.norm(img).toFixed(1), 'ms', Date.now() - t0);

const out = scriptArgs[1];

if(out) {
  cv.imwrite(out, edges);
  console.log('wrote', out);
}
