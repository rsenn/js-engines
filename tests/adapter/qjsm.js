import * as stk from 'stk';
import * as cv from 'opencv';
import { run } from './case.mjs';
console.log(JSON.stringify(run({ stk, cv, model: globalThis.process?.env?.QJS_MODEL || '/home/roman/Sources/qjs-opencv/models/u2netp.onnx' })));
