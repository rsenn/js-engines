// Bun and Deno: load the same prebuilt modules through the adapter
import { createRequire } from 'node:module';
import { run } from './case.mjs';
const dir = process.env.QJS_MODULE_DIR || '/usr/local/lib/x86_64-linux-gnu/quickjs';
const { load } = createRequire(import.meta.url)(process.env.QJS_NAPI || '../../build/qjs-api-wrap/qjs-napi.node');
console.log(JSON.stringify(run({ stk: load(`${dir}/stk.so`), cv: load(`${dir}/opencv.so`), model: process.env.QJS_MODEL || '/home/roman/Sources/quickjs/qjs-opencv/models/u2netp.onnx' })));
