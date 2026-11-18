import * as stk from 'stk';
import * as cv from 'opencv';
import { run } from './case.mjs';
console.log(JSON.stringify(run({ stk, cv, model: '/home/roman/Sources/quickjs/qjs-opencv/models/u2netp.onnx' })));
