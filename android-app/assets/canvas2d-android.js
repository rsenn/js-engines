// The Android platform of qjs-nanovg's canvas2d.js: stand-ins for the glfw, os and dom modules it imports on the desktop,
// built on the app's own 'android' module. Import this first, then canvas2d.js:
//
//   import './canvas2d-android.js';
//   import 'canvas2d.js';
//
// It sets globalThis.CANVAS2D_PLATFORM (read by canvas2d.js) and the host hooks globalThis.frame / globalThis.onTouch (app.c):
// - the host owns the window, the GL context, the clear and the buffer swap, so Window.swapBuffers() and glfw.poll() do nothing
// - timers run from the host frame callback; a delay of up to one frame (canvas2d's own loop) fires on the next frame
// - a touch is a mouse: down/move/up of the first finger become mousedown/mousemove/mouseup of button 0
// - the dom is just enough for canvas2d.js: createElement, appendChild, set/getAttribute, children, querySelector(All)
import * as android from 'android';

const FRAME_MS = 20;
const t0 = android.now();

/* ---------------------------------------------------------------- os */

const timers = new Map();
let timerId = 1;

const os = {
  setTimeout(fn, ms = 0) {
    const id = timerId++;
    timers.set(id, { fn, due: android.now() + ms, perFrame: ms <= FRAME_MS });
    return id;
  },
  clearTimeout(id) {
    timers.delete(id);
  },
};

function runTimers(now) {
  for(const [id, timer] of [...timers]) {
    if(!timers.has(id) || !(timer.perFrame || now >= timer.due)) continue;
    timers.delete(id);
    try {
      timer.fn();
    } catch(e) {
      android.log(`timer: ${e}\n${e?.stack ?? ''}`);
    }
  }
}

/* -------------------------------------------------------------- glfw */

let current = null;

class Window {
  constructor(width, height, title) {
    this.shouldClose = false;
    this.cursorPos = { x: 0, y: 0 };
    this.title = title;
    current = this;
  }

  static hint() {}

  get size() {
    const { width, height } = android.size();
    return { width, height };
  }

  set size(v) {}

  swapBuffers() {}
}

const glfw = {
  Window,
  context: { current: null },
  getTime: () => (android.now() - t0) / 1000,
  poll() {},

  // the GLFW values canvas2d.js reads (window hints and key codes)
  CONTEXT_VERSION_MAJOR: 0x22002,
  CONTEXT_VERSION_MINOR: 0x22003,
  OPENGL_PROFILE: 0x22008,
  OPENGL_CORE_PROFILE: 0x32001,
  OPENGL_FORWARD_COMPAT: 0x22006,
  SAMPLES: 0x2100d,
  KEY_SPACE: 32,
  KEY_ESCAPE: 256,
  KEY_ENTER: 257,
  KEY_TAB: 258,
  KEY_BACKSPACE: 259,
  KEY_RIGHT: 262,
  KEY_LEFT: 263,
  KEY_DOWN: 264,
  KEY_UP: 265,
  KEY_LEFT_SHIFT: 340,
  KEY_LEFT_CONTROL: 341,
  KEY_LEFT_ALT: 342,
  KEY_RIGHT_SHIFT: 344,
  KEY_RIGHT_CONTROL: 345,
  KEY_RIGHT_ALT: 346,
};

/* --------------------------------------------------------------- dom */

class Element {
  constructor(tagName) {
    this.tagName = tagName;
    this.attributes = {};
    this.children = [];
    this.parentNode = null;
  }

  setAttribute(name, value) {
    this.attributes[name] = String(value);
  }

  getAttribute(name) {
    return this.attributes[name] ?? null;
  }

  appendChild(child) {
    child.parentNode = this;
    this.children.push(child);
    return child;
  }

  // 'tag', '#id' and 'tag#id'
  matches(selector) {
    const [, tag, id] = /^([A-Za-z][\w-]*)?(?:#([\w-]+))?$/.exec(selector) ?? [];
    return (tag || id) && (!tag || tag.toLowerCase() == this.tagName.toLowerCase()) && (!id || id == this.attributes.id);
  }

  *querySelectorAll(selector) {
    for(const child of this.children) {
      if(child.matches?.(selector)) yield child;
      yield* child.querySelectorAll(selector);
    }
  }

  querySelector(selector) {
    for(const node of this.querySelectorAll(selector)) return node;
    return null;
  }
}

class Document extends Element {
  createElement(tagName) {
    return new Element(tagName);
  }
}

const dom = {
  Factory: class Factory {
    Document = { new: (init, factory) => new Document(init.tagName) };
    static set() {}
  },
  Node: { raw: node => node },
};

globalThis.CANVAS2D_PLATFORM = { os, glfw, dom };

/* ------------------------------------------------------------- host hooks */

let width = 0,
  height = 0;

globalThis.frame = (t, w, h) => {
  if(w != width || h != height) {
    width = w;
    height = h;
    current?.handleSize?.(w, h);
  }

  runTimers(t);
};

globalThis.onTouch = (kind, x, y, id) => {
  if(id != 0 || !current) return;

  current.cursorPos = { x, y };

  if(kind == 0) {
    current.handleCursorPos?.(x, y);
    current.handleMouseButton?.(0, 1, 0);
  } else if(kind == 2) {
    current.handleCursorPos?.(x, y);
  } else {
    current.handleMouseButton?.(0, 0, 0);
  }
};
