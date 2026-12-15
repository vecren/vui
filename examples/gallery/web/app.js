import { init, GalleryWindow } from "./vui-gallery.js";
import { vecsvg } from "./xml.mjs";

const canvas = document.querySelector("canvas");
const editor = document.querySelector("textarea");
const message = document.querySelector("section");
const retry = message.querySelector("button");
const inputs = { Math, performance, console, vecsvg, textCanvas: { create: (w, h) => new OffscreenCanvas(w, h) } };
let active;
let closing;

function release(app, lost = false) {
  if (app !== active) return;
  active = undefined;
  app.lost = lost;
  cancelAnimationFrame(app.raf);
  clearTimeout(app.timer);
  closing = (async () => {
    try {
      if (app.pending && !lost) {
        try { await app.pending; }
        catch { lost = true; }
      }
    } finally {
      try { app.window?.close(lost); }
      finally { if (!lost) app.device?.destroy(); }
    }
  })();
}

function fail(app, error, lost = false) {
  if (app !== active) return;
  console.error(error);
  document.body.dataset.state = "error";
  const details = [];
  for (let cause = error; cause && details.length < 6; cause = cause.cause)
    details.push(cause.message || String(cause));
  message.querySelector("p").textContent = details.join(" — ");
  message.hidden = retry.hidden = false;
  release(app, lost);
}

function schedule() {
  const app = active;
  if (!app?.window) return;
  app.dirty = true;
  clearTimeout(app.timer);
  if (app.raf || !app.window.ready()) return;
  app.raf = requestAnimationFrame(time => render(app, time));
}

function syncEditor(input) {
  if (input) {
    editor.style.left = Math.max(0, Math.min(innerWidth - 1, input.x)) + "px";
    editor.style.top = Math.max(0, Math.min(innerHeight - 1, input.y)) + "px";
    if (editor.hidden) {
      editor.hidden = false;
      editor.focus({ preventScroll: true });
    }
  } else if (!editor.hidden) {
    editor.hidden = true;
    editor.value = "";
    canvas.focus({ preventScroll: true });
  }
}

function trackSubmission(app) {
  const done = app.window.completion();
  const ordered = app.pending ? Promise.all([app.pending, done]) : done;
  const pending = app.pending = ordered.then(() => {
    if (app.lost) return;
    app.window.complete();
    if (app.pending === pending) app.pending = undefined;
    if (active === app && app.dirty) schedule();
  });
  pending.catch(error => fail(app, error, true));
}

function render(app, time) {
  if (active !== app) return;
  app.raf = 0;
  app.dirty = false;
  try {
    const { width, height } = canvas.getBoundingClientRect();
    if (!width || !height) return;
    const scale = Math.min(devicePixelRatio, app.device.limits.maxTextureDimension2D / Math.max(width, height));
    const w = Math.max(1, Math.round(width * scale));
    const h = Math.max(1, Math.round(height * scale));
    if (canvas.width !== w) canvas.width = w;
    if (canvas.height !== h) canvas.height = h;
    const continuous = app.window.draw(width, height, w, h, time);
    trackSubmission(app);
    const state = app.window.state();
    if (app.title !== state.title) {
      app.title = state.title;
      document.title = state.title + " · Vui Gallery";
    }
    canvas.style.cursor = state.cursor;
    canvas.setAttribute("aria-label", state.title + " · Vui Gallery");
    document.body.dataset.popup = String(state.popup);
    syncEditor(state.input);
    message.hidden = true;
    document.body.dataset.state = "ready";
    if (continuous || app.dirty) schedule();
    else if (state.nextTick !== undefined)
      app.timer = setTimeout(schedule, Math.max(0, state.nextTick - performance.now()));
  } catch (error) { fail(app, error); }
}

async function start() {
  if (active) return;
  const app = active = {};
  try {
    await closing;
    if (!navigator.gpu) throw Error("Open this page on localhost or HTTPS with WebGPU enabled.");
    const adapter = await navigator.gpu.requestAdapter();
    if (!adapter) throw Error("No WebGPU adapter is available.");
    const device = await adapter.requestDevice();
    if (active !== app) { device.destroy(); return; }
    app.device = device;
    device.addEventListener("uncapturederror", event => fail(app, event.error));
    device.lost.then(info => fail(app, info.message || "WebGPU device lost", true));
    const context = canvas.getContext("webgpu");
    if (!context) throw Error("Unable to create a WebGPU canvas.");
    const { width, height } = canvas.getBoundingClientRect();
    app.window = GalleryWindow.create(navigator.gpu, device, context, width, height);
    schedule();
  } catch (error) { fail(app, error); }
}

function send(method, ...args) {
  const app = active;
  if (!app?.window) return;
  try {
    app.window[method](...args);
    schedule();
  } catch (error) { fail(app, error); }
}
const modifiers = event => Number(event.shiftKey) | event.ctrlKey << 1 | event.altKey << 2 | event.metaKey << 3;
const pointers = ["pointerdown", "pointermove", "pointerup", "pointercancel", "pointerenter", "pointerleave"];
for (const [phase, type] of pointers.entries()) {
  canvas.addEventListener(type, event => {
    if (phase === 0) {
      event.preventDefault();
      canvas.setPointerCapture(event.pointerId);
      (editor.hidden ? canvas : editor).focus({ preventScroll: true });
    }
    const kind = event.pointerType === "pen" ? 1 : event.pointerType === "touch" ? 2 : 0;
    send("pointer", phase, event.pointerId, kind, event.offsetX, event.offsetY,
         Math.max(0, event.button), modifiers(event));
  });
}
canvas.addEventListener("contextmenu", event => event.preventDefault());
canvas.addEventListener("wheel", event => {
  event.preventDefault();
  const app = active;
  if (!app?.window) return;
  const pages = event.deltaMode === WheelEvent.DOM_DELTA_PAGE;
  const lines = event.deltaMode === WheelEvent.DOM_DELTA_LINE;
  // Pixel units cover both wheel notches and precise scrolling. Keep a burst on one path.
  if (lines || pages || app.lastWheel === undefined || event.timeStamp - app.lastWheel > 50)
    app.discreteWheel = lines || pages || (Math.max(Math.abs(event.deltaX), Math.abs(event.deltaY)) >= 40 &&
      (!event.deltaX || !event.deltaY));
  app.lastWheel = event.timeStamp;
  send("wheel", event.offsetX, event.offsetY, event.deltaX * (pages ? canvas.clientWidth : 1),
       event.deltaY * (pages ? canvas.clientHeight : 1), lines, app.discreteWheel, modifiers(event));
}, { passive: false });

const editingKeys = new Set(["Tab", "Enter", "Backspace", "Delete", "Escape", "Home", "End",
  "PageUp", "PageDown", "ArrowLeft", "ArrowRight", "ArrowUp", "ArrowDown"]);
const commandKeys = new Set(["KeyA", "KeyY", "KeyZ", "KeyO", "KeyD", "ArrowLeft", "ArrowRight", "Home", "End"]);
for (const type of ["keydown", "keyup"]) {
  window.addEventListener(type, event => {
    if (!active?.window || event.isComposing || event.key === "Dead") return;
    const command = event.ctrlKey || event.metaKey;
    if (command && !commandKeys.has(event.code)) return;
    if (command || editingKeys.has(event.key) || (editor.hidden && event.key === " ")) event.preventDefault();
    send("key", type === "keydown", event.key, modifiers(event), event.repeat);
  });
}

editor.addEventListener("beforeinput", event => {
  if (event.isComposing) return;
  event.preventDefault();
  if (event.inputType.startsWith("insert") && event.data) send("text", event.data, false);
  else {
    const key = { deleteContentBackward: "Backspace", deleteContentForward: "Delete",
                  insertLineBreak: "Enter", insertParagraph: "Enter" }[event.inputType];
    if (key) {
      send("key", true, key, 0, false);
      send("key", false, key, 0, false);
    }
  }
});
editor.addEventListener("compositionupdate", event => send("text", event.data, true));
editor.addEventListener("compositionend", event => {
  send("text", event.data, !event.data);
  editor.value = "";
});
for (const type of ["copy", "cut"]) {
  editor.addEventListener(type, event => {
    const text = active?.window?.selection();
    if (!text) return;
    event.preventDefault();
    event.clipboardData.setData("text/plain", text);
    if (type === "cut") {
      send("key", true, "Delete", 0, false);
      send("key", false, "Delete", 0, false);
    }
  });
}
editor.addEventListener("paste", event => {
  event.preventDefault();
  const value = event.clipboardData.getData("text/plain");
  if (value) send("text", value, false);
});
new ResizeObserver(schedule).observe(canvas);
window.addEventListener("resize", schedule);
window.addEventListener("focus", () => send("focus", true));
window.addEventListener("blur", () => send("focus", false));
window.addEventListener("pagehide", () => { if (active) release(active); });
window.addEventListener("pageshow", event => { if (event.persisted) start(); });
retry.addEventListener("click", () => location.reload());
try {
  await init(new URL("vui-gallery.wasm", import.meta.url), inputs);
  await start();
} catch (error) {
  active = {};
  fail(active, error);
}
