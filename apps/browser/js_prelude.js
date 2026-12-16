/* Browser -- the web page's JavaScript world, built on the natives of js.c ("N").
   Runs once per page before the page's own scripts. N stays inside this function:
   page scripts only see the DOM objects made here. Returns what js.c calls (ctl). */
(function (N) {
'use strict';
const G = globalThis;
const ID = Symbol('node');
const W = new Map();                       /* node number -> its object */
const LIS = new WeakMap();                 /* event target -> {type: [listener]} */
const HANDLERS = new Map();                /* compiled onclick="..." attributes */
const def = (o, props) => {
  const d = Object.getOwnPropertyDescriptors(props);
  for (const k of Reflect.ownKeys(d)) d[k].enumerable = false;
  Object.defineProperties(o, d);
};
const str = v => v === null || v === undefined ? '' : String(v);
const addMissing = (o, extra) => {        /* only what the engine does not have already */
  for (const k of Object.keys(extra)) if (!(k in o)) { try { o[k] = extra[k]; } catch (_) {} }
  return o;
};
const mix = (...objs) => {                 /* merge objects with their getters (Object.assign would call them) */
  const o = {};
  for (const x of objs) Object.defineProperties(o, Object.getOwnPropertyDescriptors(x));
  return o;
};
const report = e => {
  try { N.log(2, 'Uncaught ' + (e && e.stack ? (e.message || e) + '\n' + e.stack : e)); } catch (_) {}
};

/* --- Classes ---------------------------------------------------------------------------- */
function makeClass(name, parent, ctor) {
  const C = ctor || function () { throw new TypeError('Illegal constructor'); };
  Object.defineProperty(C, 'name', {value: name});
  if (parent) {
    C.prototype = Object.create(parent.prototype, {constructor: {value: C, writable: true, configurable: true}});
    Object.setPrototypeOf(C, parent);
  }
  Object.defineProperty(G, name, {value: C, writable: true, configurable: true});
  return C;
}

class DOMException extends Error {
  constructor(message, name) { super(message); this.name = name || 'Error'; }
  get code() { return 0; }
}
G.DOMException = DOMException;
const notFound = () => new DOMException('The node was not found', 'NotFoundError');
const hierarchy = () => new DOMException('The operation would yield an incorrect node tree', 'HierarchyRequestError');

/* events */
class Event {
  constructor(type, init) {
    if (arguments.length < 1) throw new TypeError('Event: type missing');
    init = init || {};
    this.type = String(type);
    this.bubbles = !!init.bubbles;
    this.cancelable = !!init.cancelable;
    this.composed = !!init.composed;
    this.defaultPrevented = false;
    this.target = null;
    this.currentTarget = null;
    this.eventPhase = 0;
    this.isTrusted = false;
    this.timeStamp = N.now();
    this._stop = false;
    this._stopNow = false;
    this._path = [];
  }
  preventDefault() { if (this.cancelable && !this._passive) this.defaultPrevented = true; }
  stopPropagation() { this._stop = true; }
  stopImmediatePropagation() { this._stop = this._stopNow = true; }
  composedPath() { return this._path.slice(); }
  get srcElement() { return this.target; }
  get returnValue() { return !this.defaultPrevented; }
  set returnValue(v) { if (!v) this.preventDefault(); }
  get cancelBubble() { return this._stop; }
  set cancelBubble(v) { if (v) this._stop = true; }
  initEvent(type, bubbles, cancelable) { this.type = String(type); this.bubbles = !!bubbles; this.cancelable = !!cancelable; }
}
Event.NONE = 0; Event.CAPTURING_PHASE = 1; Event.AT_TARGET = 2; Event.BUBBLING_PHASE = 3;
G.Event = Event;
class CustomEvent extends Event {
  constructor(type, init) { super(type, init); this.detail = init && init.detail !== undefined ? init.detail : null; }
  initCustomEvent(type, b, c, detail) { this.initEvent(type, b, c); this.detail = detail; }
}
class UIEvent extends Event {
  constructor(type, init) { super(type, init); this.detail = (init && init.detail) || 0; this.view = G; }
}
class MouseEvent extends UIEvent {
  constructor(type, init) {
    super(type, init);
    init = init || {};
    for (const k of ['clientX', 'clientY', 'screenX', 'screenY', 'pageX', 'pageY', 'offsetX', 'offsetY', 'movementX', 'movementY', 'button', 'buttons'])
      this[k] = +init[k] || 0;
    for (const k of ['ctrlKey', 'shiftKey', 'altKey', 'metaKey']) this[k] = !!init[k];
    this.relatedTarget = init.relatedTarget || null;
  }
  get x() { return this.clientX; }
  get y() { return this.clientY; }
  getModifierState() { return false; }
}
class PointerEvent extends MouseEvent {
  constructor(type, init) { super(type, init); this.pointerId = 1; this.pointerType = 'mouse'; this.isPrimary = true; this.width = 1; this.height = 1; this.pressure = 0; }
}
class WheelEvent extends MouseEvent {
  constructor(type, init) { super(type, init); init = init || {}; this.deltaX = +init.deltaX || 0; this.deltaY = +init.deltaY || 0; this.deltaZ = 0; this.deltaMode = 0; }
}
class KeyboardEvent extends UIEvent {
  constructor(type, init) {
    super(type, init);
    init = init || {};
    this.key = str(init.key); this.code = str(init.code); this.keyCode = +init.keyCode || 0; this.which = this.keyCode;
    this.charCode = +init.charCode || 0; this.location = 0; this.repeat = !!init.repeat; this.isComposing = false;
    for (const k of ['ctrlKey', 'shiftKey', 'altKey', 'metaKey']) this[k] = !!init[k];
  }
  getModifierState() { return false; }
}
class FocusEvent extends UIEvent { constructor(type, init) { super(type, init); this.relatedTarget = (init && init.relatedTarget) || null; } }
class InputEvent extends UIEvent {
  constructor(type, init) { super(type, init); init = init || {}; this.data = init.data === undefined ? null : init.data; this.inputType = str(init.inputType); this.isComposing = false; }
}
class SubmitEvent extends Event { constructor(type, init) { super(type, init); this.submitter = (init && init.submitter) || null; } }
class MessageEvent extends Event {
  constructor(type, init) { super(type, init); init = init || {}; this.data = init.data; this.origin = str(init.origin); this.source = init.source || null; this.ports = []; this.lastEventId = ''; }
}
class ErrorEvent extends Event {
  constructor(type, init) { super(type, init); init = init || {}; this.message = str(init.message); this.error = init.error; this.filename = str(init.filename); this.lineno = 0; this.colno = 0; }
}
class ProgressEvent extends Event {
  constructor(type, init) { super(type, init); init = init || {}; this.loaded = +init.loaded || 0; this.total = +init.total || 0; this.lengthComputable = !!init.lengthComputable; }
}
class PopStateEvent extends Event { constructor(type, init) { super(type, init); this.state = init ? init.state : null; } }
class HashChangeEvent extends Event { constructor(type, init) { super(type, init); init = init || {}; this.oldURL = str(init.oldURL); this.newURL = str(init.newURL); } }
class PageTransitionEvent extends Event { constructor(type, init) { super(type, init); this.persisted = false; } }
class TouchEvent extends UIEvent { constructor(type, init) { super(type, init); this.touches = []; this.targetTouches = []; this.changedTouches = []; } }
class AnimationEvent extends Event { constructor(type, init) { super(type, init); this.animationName = ''; } }
class TransitionEvent extends Event { constructor(type, init) { super(type, init); this.propertyName = ''; } }
class StorageEvent extends Event { constructor(type, init) { super(type, init); Object.assign(this, {key: null, oldValue: null, newValue: null, url: '', storageArea: null}, init || {}); } }
Object.assign(G, {CustomEvent, UIEvent, MouseEvent, PointerEvent, WheelEvent, KeyboardEvent, FocusEvent, InputEvent,
  SubmitEvent, MessageEvent, ErrorEvent, ProgressEvent, PopStateEvent, HashChangeEvent, PageTransitionEvent,
  TouchEvent, AnimationEvent, TransitionEvent, StorageEvent});

function handlerOf(obj, type) {
  const own = obj['on' + type];
  if (typeof own === 'function') return own;
  let el = obj;
  if (obj === G && (type === 'load' || type === 'unload' || type === 'resize' || type === 'scroll' || type === 'hashchange' || type === 'popstate' || type === 'message')) el = document.body;
  if (!el || !el[ID] || N.type(el[ID]) !== 1) return null;
  const code = N.attr(el[ID], 'on' + type);
  if (code === null) return null;
  const key = el[ID] + ':' + type;
  let h = HANDLERS.get(key);
  if (!h || h.code !== code) {
    let fn = null;
    try { fn = new Function('event', code); } catch (e) { report(e); }
    h = {code, fn};
    HANDLERS.set(key, h);
  }
  return h.fn;
}

function invoke(obj, ev, phase) {           /* phase: 1 capture, 2 at target, 3 bubble */
  ev.currentTarget = obj;
  ev.eventPhase = phase;
  if (phase !== 1) {
    const h = handlerOf(obj, ev.type);
    if (h) {
      try { if (h.call(obj, ev) === false) ev.preventDefault(); } catch (e) { report(e); }
      if (ev._stopNow) return;
    }
  }
  const map = LIS.get(obj);
  const list = map && map[ev.type];
  if (!list || !list.length) return;
  for (const l of list.slice()) {
    if (l.removed) continue;
    if (phase === 1 && !l.capture) continue;
    if (phase === 3 && l.capture) continue;
    if (l.once) { l.removed = true; const i = list.indexOf(l); if (i >= 0) list.splice(i, 1); }
    ev._passive = l.passive;
    try {
      if (typeof l.fn === 'function') l.fn.call(obj, ev);
      else if (l.fn && typeof l.fn.handleEvent === 'function') l.fn.handleEvent(ev);
    } catch (e) { report(e); }
    ev._passive = false;
    if (ev._stopNow) return;
  }
}

let currentEvent;
function dispatch(target, ev) {
  if (!(ev instanceof Event)) throw new TypeError('dispatchEvent: not an Event');
  ev.target = target;
  const path = [];
  if (target && target[ID]) {
    for (let n = target; n; n = n.parentNode) path.push(n);
    if (path[path.length - 1] === document) path.push(G);
  } else path.push(target);
  ev._path = path;
  ev._stop = ev._stopNow = false;
  const saved = currentEvent;
  currentEvent = G.event = ev;
  try {
    for (let i = path.length - 1; i > 0 && !ev._stop; i--) invoke(path[i], ev, 1);
    if (!ev._stop) invoke(path[0], ev, 2);
    if (ev.bubbles) for (let i = 1; i < path.length && !ev._stop; i++) invoke(path[i], ev, 3);
  } finally {
    ev.eventPhase = 0;
    ev.currentTarget = null;
    currentEvent = G.event = saved;
  }
  return !ev.defaultPrevented;
}

const EventTarget = makeClass('EventTarget', null, function EventTarget() {});
def(EventTarget.prototype, {
  addEventListener(type, fn, opts) {
    if (!fn) return;
    const capture = typeof opts === 'boolean' ? opts : !!(opts && opts.capture);
    const once = !!(opts && opts.once), passive = !!(opts && opts.passive);
    const signal = opts && opts.signal;
    if (signal && signal.aborted) return;
    let map = LIS.get(this);
    if (!map) { map = Object.create(null); LIS.set(this, map); }
    const list = map[type] || (map[type] = []);
    if (list.some(l => l.fn === fn && l.capture === capture)) return;
    const l = {fn, capture, once, passive, removed: false};
    list.push(l);
    if (signal) signal.addEventListener('abort', () => this.removeEventListener(type, fn, capture));
  },
  removeEventListener(type, fn, opts) {
    const capture = typeof opts === 'boolean' ? opts : !!(opts && opts.capture);
    const map = LIS.get(this);
    const list = map && map[type];
    if (!list) return;
    const i = list.findIndex(l => l.fn === fn && l.capture === capture);
    if (i >= 0) { list[i].removed = true; list.splice(i, 1); }
  },
  dispatchEvent(ev) { return dispatch(this, ev); },
});

/* nodes */
function wrap(id) {
  if (!id) return null;
  let w = W.get(id);
  if (w) return w;
  const t = N.type(id);
  if (t === 9) return document;
  let proto = Node.prototype;
  if (t === 1) {
    const name = N.name(id);
    const C = registry.get(name);
    if (C && !upgrading) return upgrade(id, C);
    proto = protoFor(name);
  } else if (t === 3) proto = Text.prototype;
  else if (t === 8) proto = Comment.prototype;
  else if (t === 11) proto = DocumentFragment.prototype;
  w = Object.create(proto);
  w[ID] = id;
  W.set(id, w);
  return w;
}
const idOf = (n, what) => {
  if (!n || !n[ID]) throw new TypeError((what || 'argument') + ' is not a Node');
  return n[ID];
};
const list = ids => {
  const a = ids.map(wrap);
  a.item = i => a[i] === undefined ? null : a[i];
  a.namedItem = name => a.find(e => e.id === name || e.getAttribute('name') === name) || null;
  return a;
};
const toNode = v => v && v[ID] ? v : document.createTextNode(str(v));

const Node = makeClass('Node', EventTarget);
const DocumentType = makeClass('DocumentType', Node);
const consts = {ELEMENT_NODE: 1, ATTRIBUTE_NODE: 2, TEXT_NODE: 3, CDATA_SECTION_NODE: 4, PROCESSING_INSTRUCTION_NODE: 7,
  COMMENT_NODE: 8, DOCUMENT_NODE: 9, DOCUMENT_TYPE_NODE: 10, DOCUMENT_FRAGMENT_NODE: 11,
  DOCUMENT_POSITION_DISCONNECTED: 1, DOCUMENT_POSITION_PRECEDING: 2, DOCUMENT_POSITION_FOLLOWING: 4,
  DOCUMENT_POSITION_CONTAINS: 8, DOCUMENT_POSITION_CONTAINED_BY: 16};
Object.assign(Node, consts);
Object.assign(Node.prototype, consts);

function insertNode(parent, node, before) {
  const pid = idOf(parent, 'parent');
  if (!node || !node[ID]) throw new TypeError('The node to insert is not a Node');
  if (before !== null && before !== undefined && before.parentNode !== parent) throw notFound();
  const bid = before ? before[ID] : 0;
  if (N.type(node[ID]) === 11) {                    /* a fragment: its children move */
    for (const k of N.kids(node[ID], false)) N.insert(pid, k, bid);
    return node;
  }
  if (!N.insert(pid, node[ID], bid)) throw hierarchy();
  const C = registry.get(N.name(node[ID]));
  if (C || hasCustom) connectedTree(node);
  return node;
}

def(Node.prototype, {
  get nodeType() { return N.type(this[ID]); },
  get nodeName() { const t = N.type(this[ID]); const n = N.name(this[ID]); return t === 1 ? n.toUpperCase() : n; },
  get parentNode() { return wrap(N.parent(this[ID])); },
  get parentElement() { const p = N.parent(this[ID]); return p && N.type(p) === 1 ? wrap(p) : null; },
  get firstChild() { return wrap(N.first(this[ID])); },
  get lastChild() { return wrap(N.last(this[ID])); },
  get nextSibling() { return wrap(N.next(this[ID])); },
  get previousSibling() { return wrap(N.prev(this[ID])); },
  get childNodes() { return list(N.kids(this[ID], false)); },
  get ownerDocument() { return N.type(this[ID]) === 9 ? null : document; },
  get isConnected() { return this.getRootNode() === document; },
  get baseURI() { return N.resolve(''); },
  get textContent() { return N.text(this[ID]); },
  set textContent(v) {
    if (N.type(this[ID]) === 9) return;
    N.setText(this[ID], str(v));
    if (N.name(this[ID]) === 'script') N.scriptAdded(this[ID]);
  },
  get nodeValue() { const t = N.type(this[ID]); return t === 3 || t === 8 ? N.text(this[ID]) : null; },
  set nodeValue(v) { const t = N.type(this[ID]); if (t === 3 || t === 8) N.setText(this[ID], str(v)); },
  getRootNode() { let n = this; for (let p; (p = n.parentNode);) n = p; return n; },
  hasChildNodes() { return N.first(this[ID]) !== 0; },
  contains(o) { for (let n = o; n; n = n.parentNode) if (n === this) return true; return false; },
  appendChild(n) {
    insertNode(this, n, null);
    if (N.name(this[ID]) === 'script') N.scriptAdded(this[ID]);
    return n;
  },
  insertBefore(n, ref) { return insertNode(this, n, ref || null); },
  removeChild(n) { if (!n || n.parentNode !== this) throw notFound(); N.remove(n[ID]); return n; },
  replaceChild(n, old) {
    if (!old || old.parentNode !== this) throw notFound();
    if (n === old) return old;
    const next = old.nextSibling === n ? n.nextSibling : old.nextSibling;
    N.remove(old[ID]);
    insertNode(this, n, next);
    return old;
  },
  cloneNode(deep) { return wrap(N.clone(this[ID], !!deep)); },
  isSameNode(o) { return o === this; },
  isEqualNode(o) { return !!o && o[ID] && N.html(o[ID], true) === N.html(this[ID], true); },
  normalize() {},
  compareDocumentPosition(o) {
    if (o === this) return 0;
    const pa = [], pb = [];
    for (let n = this; n; n = n.parentNode) pa.unshift(n);
    for (let n = o; n; n = n.parentNode) pb.unshift(n);
    if (pa[0] !== pb[0]) return 1 | 32;
    let i = 0;
    while (i < pa.length && i < pb.length && pa[i] === pb[i]) i++;
    if (i === pa.length) return 4 | 16;              /* o is inside this */
    if (i === pb.length) return 2 | 8;               /* this is inside o */
    for (let n = pa[i]; n; n = n.nextSibling) if (n === pb[i]) return 4;
    return 2;
  },
  lookupNamespaceURI() { return null; },
  isDefaultNamespace() { return true; },
});

/* things that hold children: Element, Document, DocumentFragment */
const parentMixin = {
  get children() { return list(N.kids(this[ID], true)); },
  get childElementCount() { return N.kids(this[ID], true).length; },
  get firstElementChild() { const k = N.kids(this[ID], true); return k.length ? wrap(k[0]) : null; },
  get lastElementChild() { const k = N.kids(this[ID], true); return k.length ? wrap(k[k.length - 1]) : null; },
  querySelector(sel) { return wrap(N.query(this[ID], str(sel), false)); },
  querySelectorAll(sel) { return list(N.query(this[ID], str(sel), true)); },
  getElementsByTagName(name) { return list(N.query(this[ID], str(name) || '*', true)); },
  getElementsByTagNameNS(ns, name) { return list(N.query(this[ID], str(name) || '*', true)); },
  getElementsByClassName(names) {
    const cls = str(names).trim().split(/\s+/).filter(Boolean);
    if (!cls.length) return list([]);
    return list(N.query(this[ID], cls.map(c => '.' + cssEscape(c)).join(''), true));
  },
  append(...nodes) { for (const n of nodes) insertNode(this, toNode(n), null); },
  prepend(...nodes) { const first = this.firstChild; for (const n of nodes) insertNode(this, toNode(n), first); },
  replaceChildren(...nodes) { for (const k of N.kids(this[ID], false)) N.remove(k); this.append(...nodes); },
};

/* things that are someone's child: Element, Text, Comment */
const childMixin = {
  get nextElementSibling() { for (let n = N.next(this[ID]); n; n = N.next(n)) if (N.type(n) === 1) return wrap(n); return null; },
  get previousElementSibling() { for (let n = N.prev(this[ID]); n; n = N.prev(n)) if (N.type(n) === 1) return wrap(n); return null; },
  remove() { N.remove(this[ID]); },
  before(...nodes) { const p = this.parentNode; if (p) for (const n of nodes) insertNode(p, toNode(n), this); },
  after(...nodes) { const p = this.parentNode; if (!p) return; const next = this.nextSibling; for (const n of nodes) insertNode(p, toNode(n), next); },
  replaceWith(...nodes) { const p = this.parentNode; if (!p) return; const next = this.nextSibling; N.remove(this[ID]); for (const n of nodes) insertNode(p, toNode(n), next && next.parentNode === p ? next : null); },
};

def(DocumentType.prototype, childMixin);
def(DocumentType.prototype, {get name() { return 'html'; }, get publicId() { return ''; }, get systemId() { return ''; }});
const CharacterData = makeClass('CharacterData', Node);
def(CharacterData.prototype, childMixin);
def(CharacterData.prototype, {
  get data() { return N.text(this[ID]); },
  set data(v) { N.setText(this[ID], str(v)); },
  get length() { return N.text(this[ID]).length; },
  appendData(s) { this.data += str(s); },
  substringData(o, n) { return this.data.substr(o, n); },
  insertData(o, s) { const d = this.data; this.data = d.slice(0, o) + s + d.slice(o); },
  deleteData(o, n) { const d = this.data; this.data = d.slice(0, o) + d.slice(o + n); },
  replaceData(o, n, s) { const d = this.data; this.data = d.slice(0, o) + s + d.slice(o + n); },
});
const Text = makeClass('Text', CharacterData, function Text(data) {
  if (!new.target) throw new TypeError('Illegal constructor');
  return wrap(N.createText(str(data)));
});
def(Text.prototype, {
  get wholeText() { return this.data; },
  splitText(o) { const d = this.data; this.data = d.slice(0, o); const t = document.createTextNode(d.slice(o)); this.after(t); return t; },
});
const Comment = makeClass('Comment', CharacterData, function Comment(data) {
  if (!new.target) throw new TypeError('Illegal constructor');
  return wrap(N.createComment(str(data)));
});
const DocumentFragment = makeClass('DocumentFragment', Node, function DocumentFragment() {
  if (!new.target) throw new TypeError('Illegal constructor');
  return wrap(N.createFrag());
});
def(DocumentFragment.prototype, parentMixin);
def(DocumentFragment.prototype, {
  getElementById(id) { return this.querySelector('#' + cssEscape(str(id))); },
  get innerHTML() { return N.html(this[ID], false); },
  set innerHTML(v) { N.setHTML(this[ID], str(v)); },
});
const ShadowRoot = makeClass('ShadowRoot', DocumentFragment);
def(ShadowRoot.prototype, {
  get mode() { return 'open'; },
  get delegatesFocus() { return false; },
  get activeElement() { return null; },
  get adoptedStyleSheets() { return []; },
  set adoptedStyleSheets(v) {},
});

/* --- Element ------------------------------------------------------------------------------ */
const Element = makeClass('Element', Node);
def(Element.prototype, parentMixin);
def(Element.prototype, childMixin);

const toKebab = p => p === 'cssFloat' ? 'float' : p.replace(/^(webkit|moz|ms)(?=[A-Z])/, '-$1').replace(/[A-Z]/g, c => '-' + c.toLowerCase());
const toCamel = p => p.replace(/^-(webkit|moz|ms)-/, '$1-').replace(/-([a-z])/g, (_, c) => c.toUpperCase());
function cssEscape(s) {
  return String(s).replace(/[\0-\x1f\x7f]|^-?\d|^-$|[^\w\u0080-￿-]/g, (c, i) => {
    if (c === '\0') return '�';
    if (/[\0-\x1f\x7f]/.test(c) || /^-?\d/.test(c) && i === 0) return c.length > 1 ? c[0] + '\\' + c.charCodeAt(1).toString(16) + ' ' : '\\' + c.charCodeAt(0).toString(16) + ' ';
    return '\\' + c;
  });
}

function splitDecls(s) {
  const out = [];
  let depth = 0, q = '', start = 0;
  for (let i = 0; i < s.length; i++) {
    const c = s[i];
    if (q) { if (c === q) q = ''; else if (c === '\\') i++; }
    else if (c === '"' || c === "'") q = c;
    else if (c === '(') depth++;
    else if (c === ')') depth--;
    else if (c === ';' && depth <= 0) { out.push(s.slice(start, i)); start = i + 1; }
  }
  out.push(s.slice(start));
  return out;
}
function parseStyle(s) {
  const m = new Map();
  for (const part of splitDecls(s || '')) {
    const i = part.indexOf(':');
    if (i <= 0) continue;
    const k = part.slice(0, i).trim(), v = part.slice(i + 1).trim();
    if (k) m.set(k.startsWith('--') ? k : k.toLowerCase(), v);
  }
  return m;
}
const writeStyle = (id, m) => {
  const s = [...m].map(([k, v]) => k + ': ' + v).join('; ');
  if (s) N.setAttr(id, 'style', s + ';'); else N.rmAttr(id, 'style');
};

const CSSStyleDeclaration = makeClass('CSSStyleDeclaration', null);
function styleOf(el) {
  const id = el[ID];
  const base = Object.create(CSSStyleDeclaration.prototype);
  const methods = {
    getPropertyValue(name) { return parseStyle(N.attr(id, 'style')).get(str(name).startsWith('--') ? str(name) : str(name).toLowerCase()) || ''; },
    getPropertyPriority(name) { return /!important\s*$/.test(this.getPropertyValue(name)) ? 'important' : ''; },
    setProperty(name, value, prio) {
      name = str(name);
      if (!name.startsWith('--')) name = name.toLowerCase();
      const m = parseStyle(N.attr(id, 'style'));
      if (value === null || value === undefined || value === '') m.delete(name);
      else m.set(name, str(value) + (prio === 'important' ? ' !important' : ''));
      writeStyle(id, m);
    },
    removeProperty(name) { const m = parseStyle(N.attr(id, 'style')); const old = m.get(name) || ''; m.delete(name); writeStyle(id, m); return old; },
    item(i) { return [...parseStyle(N.attr(id, 'style')).keys()][i] || ''; },
  };
  return new Proxy(base, {
    get(t, p) {
      if (typeof p === 'symbol') return t[p];
      if (p in methods) return methods[p];
      if (p === 'cssText') return N.attr(id, 'style') || '';
      if (p === 'length') return parseStyle(N.attr(id, 'style')).size;
      if (p === 'parentRule') return null;
      if (p in t) return t[p];
      if (/^\d+$/.test(p)) return methods.item(+p);
      return parseStyle(N.attr(id, 'style')).get(toKebab(p)) || '';
    },
    set(t, p, v) {
      if (typeof p === 'symbol') { t[p] = v; return true; }
      if (p === 'cssText') { if (str(v)) N.setAttr(id, 'style', str(v)); else N.rmAttr(id, 'style'); return true; }
      methods.setProperty(toKebab(p), v === null ? '' : typeof v === 'number' && v !== 0 && !/opacity|z-?index|flex|order|line-?height|font-?weight|zoom/i.test(p) ? v + 'px' : v);
      return true;
    },
    has(t, p) { return typeof p === 'string' ? true : p in t; },
  });
}

class DOMTokenList {
  constructor(el, attr) { this._el = el; this._attr = attr; }
  _get() { return str(N.attr(this._el[ID], this._attr)).split(/\s+/).filter(Boolean); }
  _set(a) { N.setAttr(this._el[ID], this._attr, a.join(' ')); }
  get length() { return this._get().length; }
  get value() { return str(N.attr(this._el[ID], this._attr)); }
  set value(v) { N.setAttr(this._el[ID], this._attr, str(v)); }
  item(i) { const a = this._get(); return i < a.length ? a[i] : null; }
  contains(t) { return this._get().includes(str(t)); }
  add(...ts) { const a = this._get(); let ch = false; for (const t of ts.map(String)) if (!a.includes(t)) { a.push(t); ch = true; } if (ch || N.attr(this._el[ID], this._attr) === null) this._set(a); }
  remove(...ts) { const a = this._get(); const b = a.filter(x => !ts.map(String).includes(x)); if (b.length !== a.length) this._set(b); }
  toggle(t, force) {
    t = str(t);
    const has = this.contains(t);
    const want = force === undefined ? !has : !!force;
    if (want && !has) this.add(t);
    if (!want && has) this.remove(t);
    return want;
  }
  replace(a, b) { const l = this._get(); const i = l.indexOf(str(a)); if (i < 0) return false; l[i] = str(b); this._set([...new Set(l)]); return true; }
  supports() { return true; }
  forEach(fn, self) { this._get().forEach((v, i) => fn.call(self, v, i, this)); }
  entries() { return this._get().entries(); }
  keys() { return this._get().keys(); }
  values() { return this._get().values(); }
  [Symbol.iterator]() { return this._get()[Symbol.iterator](); }
  toString() { return this.value; }
}
G.DOMTokenList = DOMTokenList;

const STYLE = new WeakMap(), CLASSES = new WeakMap(), DATASET = new WeakMap(), SHADOW = new WeakMap();
function datasetOf(el) {
  const id = el[ID];
  const key = p => 'data-' + String(p).replace(/[A-Z]/g, c => '-' + c.toLowerCase());
  return new Proxy({}, {
    get(t, p) { if (typeof p !== 'string') return undefined; const v = N.attr(id, key(p)); return v === null ? undefined : v; },
    set(t, p, v) { N.setAttr(id, key(p), str(v)); return true; },
    deleteProperty(t, p) { N.rmAttr(id, key(p)); return true; },
    has(t, p) { return typeof p === 'string' && N.attr(id, key(p)) !== null; },
    ownKeys() { const a = N.attrs(id), out = []; for (let i = 0; i < a.length; i += 2) if (a[i].startsWith('data-')) out.push(toCamel(a[i].slice(5))); return out; },
    getOwnPropertyDescriptor(t, p) { const v = N.attr(id, key(p)); return v === null ? undefined : {value: v, writable: true, enumerable: true, configurable: true}; },
  });
}

function rectOf(el) {
  const r = N.rect(el[ID]);
  const sy = N.view()[2];
  return new DOMRect(r[0], r[1] - sy, r[2], r[3]);
}
class DOMRectReadOnly {
  constructor(x, y, w, h) { this.x = +x || 0; this.y = +y || 0; this.width = +w || 0; this.height = +h || 0; }
  get top() { return Math.min(this.y, this.y + this.height); }
  get left() { return Math.min(this.x, this.x + this.width); }
  get right() { return Math.max(this.x, this.x + this.width); }
  get bottom() { return Math.max(this.y, this.y + this.height); }
  toJSON() { return {x: this.x, y: this.y, width: this.width, height: this.height, top: this.top, left: this.left, right: this.right, bottom: this.bottom}; }
  static fromRect(r) { r = r || {}; return new this(r.x, r.y, r.width, r.height); }
}
class DOMRect extends DOMRectReadOnly {}
G.DOMRectReadOnly = DOMRectReadOnly;
G.DOMRect = DOMRect;

def(Element.prototype, {
  get tagName() { return N.name(this[ID]).toUpperCase(); },
  get localName() { return N.name(this[ID]); },
  get namespaceURI() { return 'http://www.w3.org/1999/xhtml'; },
  get prefix() { return null; },
  get id() { return str(N.attr(this[ID], 'id')); },
  set id(v) { N.setAttr(this[ID], 'id', str(v)); },
  get className() { return str(N.attr(this[ID], 'class')); },
  set className(v) { N.setAttr(this[ID], 'class', str(v)); },
  get classList() { let c = CLASSES.get(this); if (!c) CLASSES.set(this, c = new DOMTokenList(this, 'class')); return c; },
  set classList(v) { N.setAttr(this[ID], 'class', str(v)); },
  get slot() { return str(N.attr(this[ID], 'slot')); },
  get attributes() {
    const a = N.attrs(this[ID]), out = [];
    for (let i = 0; i < a.length; i += 2) {
      const el = this, name = a[i];
      out.push({name, localName: name, nodeName: name, specified: true, ownerElement: el, namespaceURI: null, prefix: null,
        get value() { return str(N.attr(el[ID], name)); }, set value(v) { N.setAttr(el[ID], name, str(v)); },
        get nodeValue() { return this.value; }});
    }
    out.getNamedItem = n => out.find(x => x.name === str(n).toLowerCase()) || null;
    out.item = i => out[i] || null;
    return out;
  },
  getAttribute(n) { return N.attr(this[ID], str(n)); },
  getAttributeNS(ns, n) { return N.attr(this[ID], str(n)); },
  setAttribute(n, v) {
    n = str(n).toLowerCase();
    if (!/^[^\s"'>\/=\0]+$/.test(n)) throw new DOMException('Invalid attribute name', 'InvalidCharacterError');
    N.setAttr(this[ID], n, str(v));
    if (n === 'src' && N.name(this[ID]) === 'script') N.scriptAdded(this[ID]);
  },
  setAttributeNS(ns, n, v) { this.setAttribute(str(n).replace(/^.*:/, ''), v); },
  removeAttribute(n) { N.rmAttr(this[ID], str(n)); },
  removeAttributeNS(ns, n) { N.rmAttr(this[ID], str(n)); },
  hasAttribute(n) { return N.attr(this[ID], str(n)) !== null; },
  hasAttributeNS(ns, n) { return N.attr(this[ID], str(n)) !== null; },
  hasAttributes() { return N.attrs(this[ID]).length > 0; },
  getAttributeNames() { const a = N.attrs(this[ID]), out = []; for (let i = 0; i < a.length; i += 2) out.push(a[i]); return out; },
  toggleAttribute(n, force) {
    const has = this.hasAttribute(n);
    const want = force === undefined ? !has : !!force;
    if (want && !has) this.setAttribute(n, '');
    if (!want && has) this.removeAttribute(n);
    return want;
  },
  getAttributeNode(n) { return this.attributes.getNamedItem(n); },
  matches(sel) { return N.matches(this[ID], str(sel)); },
  webkitMatchesSelector(sel) { return N.matches(this[ID], str(sel)); },
  closest(sel) { for (let n = this; n && n[ID] && N.type(n[ID]) === 1; n = n.parentNode) if (N.matches(n[ID], str(sel))) return n; return null; },
  get innerHTML() { return N.html(this[ID], false); },
  set innerHTML(v) { N.setHTML(this[ID], str(v)); if (hasCustom) connectedTree(this); },
  get outerHTML() { return N.html(this[ID], true); },
  set outerHTML(v) { if (!this.parentNode) return; N.insertHTML(this[ID], 0, str(v)); N.remove(this[ID]); },
  insertAdjacentHTML(where, html) {
    const w = ['beforebegin', 'afterbegin', 'beforeend', 'afterend'].indexOf(str(where).toLowerCase());
    if (w < 0) throw new DOMException('Bad position', 'SyntaxError');
    N.insertHTML(this[ID], w, str(html));
    if (hasCustom) connectedTree(w === 0 || w === 3 ? this.parentNode : this);
  },
  insertAdjacentElement(where, el) {
    switch (str(where).toLowerCase()) {
      case 'beforebegin': if (!this.parentNode) return null; insertNode(this.parentNode, el, this); return el;
      case 'afterbegin': insertNode(this, el, this.firstChild); return el;
      case 'beforeend': insertNode(this, el, null); return el;
      case 'afterend': if (!this.parentNode) return null; insertNode(this.parentNode, el, this.nextSibling); return el;
    }
    throw new DOMException('Bad position', 'SyntaxError');
  },
  insertAdjacentText(where, text) { this.insertAdjacentElement(where, document.createTextNode(str(text))); },
  getBoundingClientRect() { return rectOf(this); },
  getClientRects() { const r = rectOf(this); const a = r.width || r.height ? [r] : []; a.item = i => a[i] || null; return a; },
  get clientWidth() { return this === document.documentElement ? N.view()[0] : N.rect(this[ID])[2]; },
  get clientHeight() { return this === document.documentElement ? N.view()[1] : N.rect(this[ID])[3]; },
  get clientTop() { return 0; },
  get clientLeft() { return 0; },
  get scrollWidth() { return N.rect(this[ID])[2]; },
  get scrollHeight() { return N.rect(this[ID])[3]; },
  get scrollTop() { return this === document.documentElement || this === document.body ? N.view()[2] : 0; },
  set scrollTop(v) { if (this === document.documentElement || this === document.body) N.scrollTo(+v || 0); },
  get scrollLeft() { return 0; },
  set scrollLeft(v) {},
  scrollIntoView() { N.scrollTo(Math.max(0, N.rect(this[ID])[1])); },
  scrollTo() {}, scrollBy() {}, scroll() {},
  attachShadow(init) {
    const root = wrap(N.createFrag());
    Object.setPrototypeOf(root, ShadowRoot.prototype);
    Object.defineProperty(root, 'host', {value: this});
    if (!init || init.mode !== 'closed') SHADOW.set(this, root);
    return root;
  },
  get shadowRoot() { return SHADOW.get(this) || null; },
  animate() { return {finished: Promise.resolve(), ready: Promise.resolve(), cancel() {}, play() {}, pause() {}, finish() {}, reverse() {}, onfinish: null, addEventListener() {}, removeEventListener() {}, currentTime: 0, playState: 'finished'}; },
  getAnimations() { return []; },
  requestFullscreen() { return Promise.reject(new DOMException('Not supported', 'NotSupportedError')); },
  requestPointerLock() {},
  setPointerCapture() {}, releasePointerCapture() {}, hasPointerCapture() { return false; },
  checkVisibility() { const r = N.rect(this[ID]); return r[2] > 0 || r[3] > 0; },
  computedStyleMap() { return new Map(); },
});

/* HTML elements */
const HTMLElement = makeClass('HTMLElement', Element, function HTMLElement() {
  if (!new.target) throw new TypeError("Failed to construct 'HTMLElement'");
  let id = upgrading;
  if (id) upgrading = 0;
  else {
    const name = names.get(new.target);
    if (!name) throw new TypeError('Illegal constructor');
    id = N.create(name);
  }
  this[ID] = id;
  W.set(id, this);
});
const reflect = (C, props) => {
  const d = {};
  for (const [prop, attr, kind] of props) {
    if (kind === 'bool') d[prop] = {get() { return N.attr(this[ID], attr) !== null; }, set(v) { if (v) N.setAttr(this[ID], attr, ''); else N.rmAttr(this[ID], attr); }, configurable: true};
    else if (kind === 'int') d[prop] = {get() { const v = parseInt(N.attr(this[ID], attr), 10); return isNaN(v) ? 0 : v; }, set(v) { N.setAttr(this[ID], attr, String(parseInt(v, 10) || 0)); }, configurable: true};
    else if (kind === 'url') d[prop] = {get() { const v = N.attr(this[ID], attr); return v === null ? '' : N.resolve(v); }, set(v) { N.setAttr(this[ID], attr, str(v)); }, configurable: true};
    else d[prop] = {get() { return str(N.attr(this[ID], attr)); }, set(v) { N.setAttr(this[ID], attr, str(v)); }, configurable: true};
  }
  Object.defineProperties(C.prototype, d);
};
reflect(HTMLElement, [['title', 'title'], ['lang', 'lang'], ['dir', 'dir'], ['hidden', 'hidden', 'bool'],
  ['accessKey', 'accesskey'], ['inert', 'inert', 'bool'], ['nonce', 'nonce'], ['autofocus', 'autofocus', 'bool'],
  ['translate', 'translate'], ['enterKeyHint', 'enterkeyhint'], ['inputMode', 'inputmode'], ['popover', 'popover']]);
def(HTMLElement.prototype, {
  get style() { let s = STYLE.get(this); if (!s) STYLE.set(this, s = styleOf(this)); return s; },
  set style(v) { N.setAttr(this[ID], 'style', str(v)); },
  get dataset() { let d = DATASET.get(this); if (!d) DATASET.set(this, d = datasetOf(this)); return d; },
  get innerText() { return N.text(this[ID]); },
  set innerText(v) { N.setText(this[ID], str(v)); },
  get outerText() { return N.text(this[ID]); },
  get tabIndex() { const v = parseInt(N.attr(this[ID], 'tabindex'), 10); return isNaN(v) ? (/^(a|button|input|select|textarea)$/.test(N.name(this[ID])) ? 0 : -1) : v; },
  set tabIndex(v) { N.setAttr(this[ID], 'tabindex', String(v | 0)); },
  get contentEditable() { return N.attr(this[ID], 'contenteditable') || 'inherit'; },
  set contentEditable(v) { N.setAttr(this[ID], 'contenteditable', str(v)); },
  get isContentEditable() { return false; },
  get draggable() { return N.attr(this[ID], 'draggable') === 'true'; },
  set draggable(v) { N.setAttr(this[ID], 'draggable', v ? 'true' : 'false'); },
  get spellcheck() { return N.attr(this[ID], 'spellcheck') !== 'false'; },
  set spellcheck(v) { N.setAttr(this[ID], 'spellcheck', v ? 'true' : 'false'); },
  get offsetParent() { const r = N.rect(this[ID]); return r[2] || r[3] ? document.body : null; },
  get offsetTop() { return N.rect(this[ID])[1]; },
  get offsetLeft() { return N.rect(this[ID])[0]; },
  get offsetWidth() { return N.rect(this[ID])[2]; },
  get offsetHeight() { return N.rect(this[ID])[3]; },
  click() { activate(this); },
  focus() { focusOn(this); },
  blur() { if (activeEl === this) focusOn(null); },
  showPopover() { this.setAttribute('data-popover-open', ''); },
  hidePopover() { this.removeAttribute('data-popover-open'); },
  togglePopover() { this.toggleAttribute('data-popover-open'); },
  attachInternals() { return {setFormValue() {}, setValidity() {}, states: new Set(), form: null}; },
});

const classes = {};
function elementClass(name, tags, props, methods) {
  const C = makeClass(name, HTMLElement);
  if (props) reflect(C, props);
  if (methods) def(C.prototype, methods);
  for (const t of tags) classes[t] = C;
  return C;
}
const formOf = el => {
  const f = N.attr(el[ID], 'form');
  if (f) { const x = document.getElementById(f); if (x) return x; }
  return el.closest('form');
};
const inputType = el => {
  const n = N.name(el[ID]);
  const t = str(N.attr(el[ID], 'type')).toLowerCase();
  if (n === 'button') return t === 'reset' || t === 'button' ? t : 'submit';
  if (n === 'select') return el.multiple ? 'select-multiple' : 'select-one';
  if (n === 'textarea') return 'textarea';
  return t || 'text';
};
const formField = {
  get form() { return formOf(this); },
  get type() { return inputType(this); },
  set type(v) { N.setAttr(this[ID], 'type', str(v)); },
  get value() { return N.value(this[ID]); },
  set value(v) { N.setValue(this[ID], str(v)); },
  get validity() { return {valid: true, valueMissing: false, typeMismatch: false, patternMismatch: false, tooLong: false, tooShort: false, rangeUnderflow: false, rangeOverflow: false, stepMismatch: false, badInput: false, customError: false}; },
  get validationMessage() { return ''; },
  get willValidate() { return true; },
  get labels() { const id = this.id; return list(id ? N.query(N.special(0), 'label[for="' + cssEscape(id) + '"]', true) : []); },
  checkValidity() { return true; },
  reportValidity() { return true; },
  setCustomValidity() {},
};
const fieldProps = [['name', 'name'], ['disabled', 'disabled', 'bool'], ['required', 'required', 'bool'], ['autocomplete', 'autocomplete']];
elementClass('HTMLInputElement', ['input'], fieldProps.concat([['placeholder', 'placeholder'], ['readOnly', 'readonly', 'bool'],
  ['multiple', 'multiple', 'bool'], ['min', 'min'], ['max', 'max'], ['step', 'step'], ['pattern', 'pattern'],
  ['defaultValue', 'value'], ['defaultChecked', 'checked', 'bool'], ['accept', 'accept'], ['alt', 'alt'],
  ['size', 'size', 'int'], ['src', 'src', 'url'], ['formAction', 'formaction', 'url'], ['dirName', 'dirname']]), mix(formField, {
  get checked() { return N.checked(this[ID]); },
  set checked(v) { N.setChecked(this[ID], !!v); },
  get indeterminate() { return false; }, set indeterminate(v) {},
  get valueAsNumber() { const v = parseFloat(this.value); return isNaN(v) ? NaN : v; },
  set valueAsNumber(v) { this.value = String(v); },
  get valueAsDate() { return null; }, set valueAsDate(v) {},
  get maxLength() { const v = parseInt(N.attr(this[ID], 'maxlength'), 10); return isNaN(v) ? -1 : v; },
  set maxLength(v) { N.setAttr(this[ID], 'maxlength', String(v)); },
  get files() { return null; },
  get list() { const id = N.attr(this[ID], 'list'); return id ? document.getElementById(id) : null; },
  get selectionStart() { return this.value.length; }, set selectionStart(v) {},
  get selectionEnd() { return this.value.length; }, set selectionEnd(v) {},
  get selectionDirection() { return 'none'; },
  select() {}, setSelectionRange() {}, setRangeText() {}, stepUp() {}, stepDown() {}, showPicker() {},
}));
elementClass('HTMLTextAreaElement', ['textarea'], fieldProps.concat([['placeholder', 'placeholder'], ['readOnly', 'readonly', 'bool'],
  ['rows', 'rows', 'int'], ['cols', 'cols', 'int'], ['wrap', 'wrap']]), mix(formField, {
  get defaultValue() { return N.text(this[ID]); }, set defaultValue(v) { N.setText(this[ID], str(v)); },
  get textLength() { return this.value.length; },
  get maxLength() { const v = parseInt(N.attr(this[ID], 'maxlength'), 10); return isNaN(v) ? -1 : v; },
  get selectionStart() { return this.value.length; }, set selectionStart(v) {},
  get selectionEnd() { return this.value.length; }, set selectionEnd(v) {},
  select() {}, setSelectionRange() {}, setRangeText() {},
}));
elementClass('HTMLButtonElement', ['button'], fieldProps.concat([['formAction', 'formaction', 'url'], ['formMethod', 'formmethod'],
  ['formNoValidate', 'formnovalidate', 'bool'], ['formTarget', 'formtarget']]), mix(formField, {
  get value() { return str(N.attr(this[ID], 'value')); }, set value(v) { N.setAttr(this[ID], 'value', str(v)); },
}));
const optionsOf = sel => list(N.query(sel[ID], 'option', true));
elementClass('HTMLSelectElement', ['select'], fieldProps.concat([['multiple', 'multiple', 'bool'], ['size', 'size', 'int']]), mix(formField, {
  get options() { const o = optionsOf(this); o.add = (opt, before) => this.add(opt, before); o.remove = i => this.remove(i); o.selectedIndex = this.selectedIndex; return o; },
  get length() { return optionsOf(this).length; },
  get selectedIndex() { const o = optionsOf(this); const i = o.findIndex(x => N.checked(x[ID])); return i >= 0 ? i : o.length && !this.multiple ? 0 : -1; },
  set selectedIndex(i) { const o = optionsOf(this); for (let k = 0; k < o.length; k++) N.setChecked(o[k][ID], k === +i); },
  get selectedOptions() { const o = optionsOf(this); const i = this.selectedIndex; return list(this.multiple ? o.filter(x => N.checked(x[ID])).map(x => x[ID]) : i >= 0 ? [o[i][ID]] : []); },
  item(i) { return optionsOf(this)[i] || null; },
  namedItem(n) { return optionsOf(this).find(o => o.id === n || o.getAttribute('name') === n) || null; },
  add(opt, before) { const ref = typeof before === 'number' ? optionsOf(this)[before] || null : before || null; insertNode(ref ? ref.parentNode : this, opt, ref); },
  remove(i) { if (i === undefined) { childMixin.remove.call(this); return; } const o = optionsOf(this)[i]; if (o) o.remove(); },
}));
elementClass('HTMLOptionElement', ['option'], [['disabled', 'disabled', 'bool'], ['label', 'label'], ['defaultSelected', 'selected', 'bool']], {
  get value() { return N.value(this[ID]); }, set value(v) { N.setAttr(this[ID], 'value', str(v)); },
  get text() { return N.text(this[ID]).replace(/\s+/g, ' ').trim(); }, set text(v) { N.setText(this[ID], str(v)); },
  get selected() { return N.checked(this[ID]); }, set selected(v) { N.setChecked(this[ID], !!v); },
  get index() { const s = this.closest('select'); return s ? optionsOf(s).indexOf(this) : 0; },
  get form() { const s = this.closest('select'); return s ? s.form : null; },
});
elementClass('HTMLOptGroupElement', ['optgroup'], [['disabled', 'disabled', 'bool'], ['label', 'label']]);
const FIELDS = 'input,select,textarea,button,fieldset,output,object';
elementClass('HTMLFormElement', ['form'], [['name', 'name'], ['method', 'method'], ['enctype', 'enctype'], ['target', 'target'],
  ['noValidate', 'novalidate', 'bool'], ['acceptCharset', 'accept-charset'], ['autocomplete', 'autocomplete']], {
  get action() { const v = N.attr(this[ID], 'action'); return v ? N.resolve(v) : N.url(); },
  set action(v) { N.setAttr(this[ID], 'action', str(v)); },
  get elements() {
    const id = this.id;
    const ids = N.query(this[ID], FIELDS, true);
    if (id) for (const x of N.query(N.special(0), '[form="' + cssEscape(id) + '"]', true)) if (!ids.includes(x)) ids.push(x);
    const a = list(ids);
    for (const e of a) { const n = e.getAttribute('name') || e.id; if (n && !(n in a)) a[n] = e; }
    return a;
  },
  get length() { return N.query(this[ID], FIELDS, true).length; },
  submit() { N.submit(this[ID]); },
  requestSubmit(submitter) {
    if (dispatch(this, new SubmitEvent('submit', {bubbles: true, cancelable: true, submitter: submitter || null}))) N.submit(this[ID]);
  },
  reset() { dispatch(this, new Event('reset', {bubbles: true, cancelable: true})); },
  checkValidity() { return true; },
  reportValidity() { return true; },
});
const urlParts = {
  get protocol() { return new URL(this.href || 'about:blank').protocol; },
  get host() { return this.href ? new URL(this.href).host : ''; },
  get hostname() { return this.href ? new URL(this.href).hostname : ''; },
  get port() { return this.href ? new URL(this.href).port : ''; },
  get pathname() { return this.href ? new URL(this.href).pathname : ''; },
  get search() { return this.href ? new URL(this.href).search : ''; },
  get hash() { return this.href ? new URL(this.href).hash : ''; },
  get origin() { return this.href ? new URL(this.href).origin : ''; },
  set hash(v) { const u = new URL(this.href); u.hash = v; this.href = u.href; },
  set search(v) { const u = new URL(this.href); u.search = v; this.href = u.href; },
  set pathname(v) { const u = new URL(this.href); u.pathname = v; this.href = u.href; },
  toString() { return this.href; },
};
elementClass('HTMLAnchorElement', ['a'], [['href', 'href', 'url'], ['target', 'target'], ['rel', 'rel'], ['download', 'download'],
  ['hreflang', 'hreflang'], ['type', 'type'], ['referrerPolicy', 'referrerpolicy'], ['ping', 'ping']], mix(urlParts, {
  get text() { return N.text(this[ID]); }, set text(v) { N.setText(this[ID], str(v)); },
  get relList() { return new DOMTokenList(this, 'rel'); },
}));
elementClass('HTMLAreaElement', ['area'], [['href', 'href', 'url'], ['target', 'target'], ['alt', 'alt'], ['rel', 'rel'], ['shape', 'shape'], ['coords', 'coords']], urlParts);
elementClass('HTMLImageElement', ['img'], [['alt', 'alt'], ['srcset', 'srcset'], ['sizes', 'sizes'], ['crossOrigin', 'crossorigin'],
  ['useMap', 'usemap'], ['isMap', 'ismap', 'bool'], ['loading', 'loading'], ['decoding', 'decoding'], ['referrerPolicy', 'referrerpolicy'],
  ['fetchPriority', 'fetchpriority']], {
  get src() { const v = N.attr(this[ID], 'src'); return v === null ? '' : N.resolve(v); },
  set src(v) { N.setAttr(this[ID], 'src', str(v)); const me = this; setTimeout(() => dispatch(me, new Event('load')), 0); },
  get currentSrc() { return this.src; },
  get width() { const a = N.attr(this[ID], 'width'); return a !== null ? parseInt(a, 10) || 0 : N.rect(this[ID])[2]; },
  set width(v) { N.setAttr(this[ID], 'width', String(v | 0)); },
  get height() { const a = N.attr(this[ID], 'height'); return a !== null ? parseInt(a, 10) || 0 : N.rect(this[ID])[3]; },
  set height(v) { N.setAttr(this[ID], 'height', String(v | 0)); },
  get naturalWidth() { return N.rect(this[ID])[2]; },
  get naturalHeight() { return N.rect(this[ID])[3]; },
  get complete() { return true; },
  decode() { return Promise.resolve(); },
});
elementClass('HTMLScriptElement', ['script'], [['type', 'type'], ['async', 'async', 'bool'], ['defer', 'defer', 'bool'],
  ['charset', 'charset'], ['crossOrigin', 'crossorigin'], ['noModule', 'nomodule', 'bool'], ['integrity', 'integrity'],
  ['referrerPolicy', 'referrerpolicy'], ['nonce', 'nonce']], {
  get src() { const v = N.attr(this[ID], 'src'); return v === null ? '' : N.resolve(v); },
  set src(v) { N.setAttr(this[ID], 'src', str(v)); N.scriptAdded(this[ID]); },
  get text() { return N.text(this[ID]); },
  set text(v) { N.setText(this[ID], str(v)); N.scriptAdded(this[ID]); },
});
HTMLScriptElement.supports = t => t === 'classic';
elementClass('HTMLLinkElement', ['link'], [['href', 'href', 'url'], ['rel', 'rel'], ['type', 'type'], ['media', 'media'],
  ['as', 'as'], ['crossOrigin', 'crossorigin'], ['hreflang', 'hreflang'], ['integrity', 'integrity'], ['sizes', 'sizes'],
  ['disabled', 'disabled', 'bool'], ['fetchPriority', 'fetchpriority'], ['referrerPolicy', 'referrerpolicy']], {
  get relList() { return new DOMTokenList(this, 'rel'); },
  get sheet() { return null; },
});
elementClass('HTMLStyleElement', ['style'], [['media', 'media'], ['type', 'type'], ['disabled', 'disabled', 'bool']], {
  get sheet() { return {cssRules: [], insertRule() { return 0; }, deleteRule() {}, replaceSync() {}}; },
});
elementClass('HTMLMetaElement', ['meta'], [['name', 'name'], ['content', 'content'], ['httpEquiv', 'http-equiv'], ['charset', 'charset']]);
elementClass('HTMLIFrameElement', ['iframe'], [['src', 'src', 'url'], ['name', 'name'], ['width', 'width'], ['height', 'height'],
  ['allow', 'allow'], ['loading', 'loading'], ['referrerPolicy', 'referrerpolicy'], ['srcdoc', 'srcdoc']], {
  get contentWindow() { return null; },
  get contentDocument() { return null; },
  get sandbox() { return new DOMTokenList(this, 'sandbox'); },
});
const HTMLMediaElement = elementClass('HTMLMediaElement', [], [['src', 'src', 'url'], ['autoplay', 'autoplay', 'bool'],
  ['loop', 'loop', 'bool'], ['controls', 'controls', 'bool'], ['preload', 'preload'], ['crossOrigin', 'crossorigin'],
  ['defaultMuted', 'muted', 'bool']], {
  play() { return Promise.reject(new DOMException('Videos and sound cannot be played in this browser yet', 'NotSupportedError')); },
  pause() {}, load() {}, canPlayType() { return ''; }, addTextTrack() { return {}; }, fastSeek() {},
  get paused() { return true; }, get ended() { return false; }, get seeking() { return false; },
  get currentSrc() { return this.src; }, get readyState() { return 0; }, get networkState() { return 3; },
  get duration() { return NaN; }, get currentTime() { return 0; }, set currentTime(v) {},
  get volume() { return 1; }, set volume(v) {}, get muted() { return this.hasAttribute('muted'); }, set muted(v) {},
  get playbackRate() { return 1; }, set playbackRate(v) {}, get buffered() { return {length: 0, start() { return 0; }, end() { return 0; }}; },
  get textTracks() { return []; }, get error() { return null; }, get srcObject() { return null; }, set srcObject(v) {},
});
const media = (name, tags, props) => { const C = makeClass(name, HTMLMediaElement); if (props) reflect(C, props); for (const t of tags) classes[t] = C; return C; };
media('HTMLVideoElement', ['video'], [['poster', 'poster', 'url'], ['width', 'width', 'int'], ['height', 'height', 'int'], ['playsInline', 'playsinline', 'bool']]);
media('HTMLAudioElement', ['audio']);
G.Audio = function Audio(src) { const a = document.createElement('audio'); if (src !== undefined) a.src = src; return a; };
elementClass('HTMLCanvasElement', ['canvas'], [['width', 'width', 'int'], ['height', 'height', 'int']], {
  getContext() { return null; }, toDataURL() { return 'data:,'; }, toBlob(cb) { setTimeout(() => cb(null), 0); },
  captureStream() { return null; }, transferControlToOffscreen() { throw new DOMException('Not supported', 'NotSupportedError'); },
});
const TEMPLATE = new WeakMap();
elementClass('HTMLTemplateElement', ['template'], [], {
  get content() {
    let f = TEMPLATE.get(this);
    if (!f) {
      f = wrap(N.createFrag());
      for (const k of N.kids(this[ID], false)) N.insert(f[ID], k, 0);
      TEMPLATE.set(this, f);
    }
    return f;
  },
  get innerHTML() { return this.content.innerHTML; },
  set innerHTML(v) { this.content.innerHTML = v; },
});
elementClass('HTMLDialogElement', ['dialog'], [['open', 'open', 'bool'], ['returnValue', 'data-return-value']], {
  show() { this.open = true; }, showModal() { this.open = true; },
  close(v) { if (v !== undefined) this.returnValue = v; this.open = false; dispatch(this, new Event('close')); },
  requestClose(v) { this.close(v); },
});
elementClass('HTMLDetailsElement', ['details'], [['open', 'open', 'bool'], ['name', 'name']]);
elementClass('HTMLLabelElement', ['label'], [['htmlFor', 'for']], {
  get control() { const f = this.htmlFor; return f ? document.getElementById(f) : this.querySelector('input,select,textarea,button'); },
  get form() { const c = this.control; return c ? c.form : null; },
});
elementClass('HTMLFieldSetElement', ['fieldset'], [['disabled', 'disabled', 'bool'], ['name', 'name']], {
  get elements() { return list(N.query(this[ID], FIELDS, true)); }, get form() { return formOf(this); }, get type() { return 'fieldset'; },
});
elementClass('HTMLOutputElement', ['output'], [['name', 'name']], {
  get value() { return N.text(this[ID]); }, set value(v) { N.setText(this[ID], str(v)); }, get form() { return formOf(this); },
});
elementClass('HTMLProgressElement', ['progress'], [['max', 'max'], ['value', 'value']]);
elementClass('HTMLMeterElement', ['meter'], [['min', 'min'], ['max', 'max'], ['value', 'value'], ['low', 'low'], ['high', 'high'], ['optimum', 'optimum']]);
elementClass('HTMLTableElement', ['table'], [['border', 'border'], ['width', 'width']], {
  get rows() { return list(N.query(this[ID], 'tr', true)); },
  get tBodies() { return list(N.query(this[ID], 'tbody', true)); },
  get tHead() { return this.querySelector('thead'); },
  get tFoot() { return this.querySelector('tfoot'); },
  get caption() { return this.querySelector('caption'); },
});
elementClass('HTMLTableRowElement', ['tr'], [], {
  get cells() { return list(N.query(this[ID], 'td,th', true).filter(c => N.parent(c) === this[ID])); },
  get rowIndex() { const t = this.closest('table'); return t ? t.rows.indexOf(this) : -1; },
});
elementClass('HTMLTableCellElement', ['td', 'th'], [['colSpan', 'colspan', 'int'], ['rowSpan', 'rowspan', 'int'], ['headers', 'headers'], ['scope', 'scope']], {
  get cellIndex() { const r = this.parentNode; return r && r.cells ? r.cells.indexOf(this) : -1; },
});
elementClass('HTMLTableSectionElement', ['thead', 'tbody', 'tfoot'], [], { get rows() { return list(N.query(this[ID], 'tr', true)); } });
elementClass('HTMLSourceElement', ['source'], [['src', 'src', 'url'], ['srcset', 'srcset'], ['sizes', 'sizes'], ['media', 'media'], ['type', 'type']]);
elementClass('HTMLTimeElement', ['time'], [['dateTime', 'datetime']]);
elementClass('HTMLDataElement', ['data'], [['value', 'value']]);
elementClass('HTMLLIElement', ['li'], [['value', 'value', 'int']]);
elementClass('HTMLOListElement', ['ol'], [['start', 'start', 'int'], ['reversed', 'reversed', 'bool'], ['type', 'type']]);
elementClass('HTMLQuoteElement', ['q', 'blockquote'], [['cite', 'cite', 'url']]);
elementClass('HTMLModElement', ['ins', 'del'], [['cite', 'cite', 'url'], ['dateTime', 'datetime']]);
elementClass('HTMLEmbedElement', ['embed'], [['src', 'src', 'url'], ['type', 'type'], ['width', 'width'], ['height', 'height']]);
elementClass('HTMLObjectElement', ['object'], [['data', 'data', 'url'], ['type', 'type'], ['name', 'name'], ['width', 'width'], ['height', 'height']], {
  get contentDocument() { return null; }, get contentWindow() { return null; },
});
for (const [name, tags] of [['HTMLDivElement', ['div']], ['HTMLSpanElement', ['span']], ['HTMLParagraphElement', ['p']],
  ['HTMLHeadingElement', ['h1', 'h2', 'h3', 'h4', 'h5', 'h6']], ['HTMLUListElement', ['ul']], ['HTMLDListElement', ['dl']],
  ['HTMLBRElement', ['br']], ['HTMLHRElement', ['hr']], ['HTMLPreElement', ['pre', 'listing', 'xmp']],
  ['HTMLBodyElement', ['body']], ['HTMLHeadElement', ['head']], ['HTMLHtmlElement', ['html']], ['HTMLTitleElement', ['title']],
  ['HTMLBaseElement', ['base']], ['HTMLPictureElement', ['picture']], ['HTMLTrackElement', ['track']], ['HTMLMapElement', ['map']],
  ['HTMLLegendElement', ['legend']], ['HTMLTableCaptionElement', ['caption']], ['HTMLTableColElement', ['col', 'colgroup']],
  ['HTMLMenuElement', ['menu']], ['HTMLSlotElement', ['slot']], ['HTMLDirectoryElement', ['dir']], ['HTMLFontElement', ['font']]])
  elementClass(name, tags);
const HTMLUnknownElement = makeClass('HTMLUnknownElement', HTMLElement);
const SVGElement = makeClass('SVGElement', Element);
def(SVGElement.prototype, {
  get style() { let s = STYLE.get(this); if (!s) STYLE.set(this, s = styleOf(this)); return s; },
  get dataset() { let d = DATASET.get(this); if (!d) DATASET.set(this, d = datasetOf(this)); return d; },
  get namespaceURI() { return 'http://www.w3.org/2000/svg'; },
  get tagName() { return N.name(this[ID]); },
  get ownerSVGElement() { return this.closest('svg'); },
  getBBox() { const r = N.rect(this[ID]); return new DOMRect(0, 0, r[2], r[3]); },
  focus() {}, blur() {},
});
const SVGGraphicsElement = makeClass('SVGGraphicsElement', SVGElement);
const SVGSVGElement = makeClass('SVGSVGElement', SVGGraphicsElement);
const SVG_TAGS = new Set(['svg', 'path', 'g', 'circle', 'rect', 'line', 'polyline', 'polygon', 'ellipse', 'use', 'defs', 'symbol',
  'text', 'tspan', 'lineargradient', 'radialgradient', 'stop', 'clippath', 'mask', 'pattern', 'image', 'title', 'desc', 'filter', 'foreignobject']);
function protoFor(name) {
  if (name === 'svg') return SVGSVGElement.prototype;
  const C = classes[name];
  if (C) return C.prototype;
  if (SVG_TAGS.has(name) && name !== 'title' && name !== 'image') return SVGGraphicsElement.prototype;
  return /^[a-z][a-z0-9]*-/.test(name) || /^(abbr|address|article|aside|b|bdi|bdo|big|center|cite|code|dd|dfn|dt|em|figcaption|figure|footer|header|hgroup|i|kbd|main|mark|nav|noscript|rp|rt|ruby|s|samp|search|section|small|strike|strong|sub|summary|sup|tt|u|var|wbr|acronym|noframes|noembed|plaintext|nobr)$/.test(name)
    ? HTMLElement.prototype : HTMLUnknownElement.prototype;
}

/* custom elements */
const registry = new Map(), names = new Map(), whenDefined = new Map();
let upgrading = 0, hasCustom = false;
function upgrade(id, C) {
  upgrading = id;
  let o = null;
  try { o = new C(); } catch (e) { report(e); }
  upgrading = 0;
  if (!o || o[ID] !== id) {                    /* a constructor that went wrong: a plain element */
    o = Object.create(C.prototype);
    o[ID] = id;
    W.set(id, o);
  }
  return o;
}
function connectedTree(root) {
  if (!root || !root[ID] || !hasCustom || !root.isConnected) return;
  const ids = N.type(root[ID]) === 1 ? [root[ID]] : [];
  for (const name of registry.keys()) for (const x of N.query(root[ID], name, true)) ids.push(x);
  for (const id of ids) {
    const name = N.name(id);
    if (!registry.has(name)) continue;
    const el = wrap(id);
    if (el._connected) continue;
    el._connected = true;
    if (typeof el.connectedCallback === 'function') { try { el.connectedCallback(); } catch (e) { report(e); } }
  }
}
G.customElements = {
  define(name, C, opts) {
    name = str(name).toLowerCase();
    if (registry.has(name)) throw new DOMException('"' + name + '" is already defined', 'NotSupportedError');
    registry.set(name, C);
    names.set(C, name);
    hasCustom = true;
    const attrs = C.observedAttributes;
    for (const id of N.query(N.special(0), name, true)) {
      W.delete(id);
      const el = upgrade(id, C);
      if (Array.isArray(attrs) && typeof el.attributeChangedCallback === 'function')
        for (const a of attrs) { const v = N.attr(id, a); if (v !== null) try { el.attributeChangedCallback(a, null, v); } catch (e) { report(e); } }
    }
    connectedTree(document.documentElement);
    const w = whenDefined.get(name);
    if (w) { w.resolve(C); whenDefined.delete(name); }
  },
  get(name) { return registry.get(str(name).toLowerCase()); },
  getName(C) { return names.get(C) || null; },
  whenDefined(name) {
    name = str(name).toLowerCase();
    if (registry.has(name)) return Promise.resolve(registry.get(name));
    let w = whenDefined.get(name);
    if (!w) { let res; const pr = new Promise(r => { res = r; }); w = {promise: pr, resolve: res}; whenDefined.set(name, w); }
    return w.promise;
  },
  upgrade(root) { connectedTree(root); },
};

/* --- Document ------------------------------------------------------------------------------- */
const Document = makeClass('Document', Node);
const HTMLDocument = makeClass('HTMLDocument', Document);
def(Document.prototype, parentMixin);
let readyState = 'loading', activeEl = null;
const document = Object.create(HTMLDocument.prototype);
document[ID] = N.special(0);
W.set(document[ID], document);
function focusOn(el) {
  if (activeEl === el) return;
  const old = activeEl;
  activeEl = el;
  if (old) { dispatch(old, new FocusEvent('blur', {relatedTarget: el})); dispatch(old, new FocusEvent('focusout', {bubbles: true, relatedTarget: el})); }
  if (el) { dispatch(el, new FocusEvent('focus', {relatedTarget: old})); dispatch(el, new FocusEvent('focusin', {bubbles: true, relatedTarget: old})); }
}
function activate(el) {                       /* el.click(): the event, then what the browser does */
  const name = N.name(el[ID]);
  const type = inputType(el);
  const toggles = name === 'input' && (type === 'checkbox' || type === 'radio');
  const was = toggles ? N.checked(el[ID]) : false;
  if (toggles) N.setChecked(el[ID], type === 'radio' ? true : !was);
  const ok = dispatch(el, new MouseEvent('click', {bubbles: true, cancelable: true, composed: true, detail: 1}));
  if (!ok) { if (toggles) N.setChecked(el[ID], was); return; }
  if (toggles) {
    dispatch(el, new InputEvent('input', {bubbles: true}));
    dispatch(el, new Event('change', {bubbles: true}));
    return;
  }
  const link = el.closest('a[href],area[href]');
  if (link) { const href = N.attr(link[ID], 'href'); if (/^javascript:/i.test(href)) runUrl(href); else N.nav(href); return; }
  if ((name === 'button' || (name === 'input' && (type === 'submit' || type === 'image'))) && type === 'submit') {
    const f = formOf(el);
    if (f) f.requestSubmit(el);
  }
  if (name === 'label') { const c = el.control; if (c && c !== el) activate(c); }
  if (name === 'summary') { const d = el.parentNode; if (d && N.name(d[ID]) === 'details') d.open = !d.open; }
}
function runUrl(href) {
  let code = href.replace(/^javascript:/i, '');
  try { code = decodeURIComponent(code); } catch (_) {}
  try { (0, eval)(code); } catch (e) { report(e); }
}
const docQuery = sel => list(N.query(N.special(0), sel, true));
def(Document.prototype, {
  get documentElement() { return wrap(N.special(1)); },
  get head() { return wrap(N.special(2)); },
  get body() { return wrap(N.special(3)); },
  set body(v) {},
  get title() { return N.title(); },
  set title(v) {
    N.setTitle(str(v));
    let t = N.query(N.special(0), 'head title', false) || N.query(N.special(0), 'title', false);
    if (t) N.setText(t, str(v));
  },
  get cookie() { return N.cookie(); },
  set cookie(v) { N.setCookie(str(v)); },
  get readyState() { return readyState; },
  get URL() { return N.url(); },
  get documentURI() { return N.url(); },
  get baseURI() { return N.resolve(''); },
  get referrer() { return ''; },
  get domain() { return location.hostname; },
  set domain(v) {},
  get location() { return location; },
  set location(v) { location.href = v; },
  get defaultView() { return G; },
  get characterSet() { return 'UTF-8'; },
  get charset() { return 'UTF-8'; },
  get inputEncoding() { return 'UTF-8'; },
  get contentType() { return 'text/html'; },
  get compatMode() { return 'CSS1Compat'; },
  get doctype() { return {name: 'html', publicId: '', systemId: '', nodeType: 10}; },
  get hidden() { return false; },
  get visibilityState() { return 'visible'; },
  get activeElement() { return activeEl || this.body; },
  get currentScript() { return wrap(N.currentScript()); },
  get scrollingElement() { return this.documentElement; },
  get forms() { return docQuery('form'); },
  get images() { return docQuery('img'); },
  get links() { return docQuery('a[href],area[href]'); },
  get scripts() { return docQuery('script'); },
  get anchors() { return docQuery('a[name]'); },
  get embeds() { return docQuery('embed'); },
  get plugins() { return docQuery('embed'); },
  get styleSheets() { return []; },
  get adoptedStyleSheets() { return []; },
  set adoptedStyleSheets(v) {},
  get fonts() { return fonts; },
  get fullscreenElement() { return null; },
  get fullscreenEnabled() { return false; },
  get pointerLockElement() { return null; },
  get pictureInPictureElement() { return null; },
  get designMode() { return 'off'; },
  set designMode(v) {},
  get dir() { return str(N.attr(N.special(1), 'dir')); },
  get lastModified() { return new Date().toLocaleString(); },
  get timeline() { return {currentTime: N.now()}; },
  get implementation() { return implementation; },
  get nodeName() { return '#document'; },
  get textContent() { return null; },
  set textContent(v) {},
  getElementById(id) { return wrap(N.byId(str(id))); },
  getElementsByName(n) { return docQuery('[name="' + cssEscape(str(n)) + '"]'); },
  createElement(name, opts) {
    name = str(name).toLowerCase();
    if (!/^[a-z_:][\w.:-]*$/i.test(name) && !/^[a-z][^\s>\/]*$/.test(name)) throw new DOMException('Invalid element name', 'InvalidCharacterError');
    const C = registry.get(name);
    if (C) { const e = new C(); return e; }
    return wrap(N.create(name));
  },
  createElementNS(ns, qname) { return this.createElement(str(qname).replace(/^.*:/, '')); },
  createTextNode(s) { return wrap(N.createText(str(s))); },
  createComment(s) { return wrap(N.createComment(str(s))); },
  createCDATASection(s) { return wrap(N.createText(str(s))); },
  createProcessingInstruction() { return wrap(N.createComment('')); },
  createDocumentFragment() { return wrap(N.createFrag()); },
  createAttribute(n) { return {name: str(n), value: ''}; },
  createEvent(type) {
    const C = {mouseevent: MouseEvent, mouseevents: MouseEvent, keyboardevent: KeyboardEvent, customevent: CustomEvent, uievent: UIEvent, uievents: UIEvent, focusevent: FocusEvent}[str(type).toLowerCase()] || Event;
    return new C('');
  },
  createRange() { return new Range(); },
  createTreeWalker(root, what, filter) { return new TreeWalker(root, what, filter); },
  createNodeIterator(root, what, filter) { const w = new TreeWalker(root, what, filter); return {nextNode: () => w.nextNode(), previousNode: () => null, detach() {}, get root() { return root; }}; },
  importNode(n, deep) { return n.cloneNode(deep); },
  adoptNode(n) { if (n.parentNode) n.parentNode.removeChild(n); return n; },
  elementFromPoint() { return null; },
  elementsFromPoint() { return []; },
  caretRangeFromPoint() { return null; },
  getSelection() { return selection; },
  hasFocus() { return true; },
  execCommand() { return false; },
  queryCommandSupported() { return false; },
  queryCommandEnabled() { return false; },
  exitFullscreen() { return Promise.resolve(); },
  exitPointerLock() {},
  getAnimations() { return []; },
  startViewTransition(cb) {
    const done = Promise.resolve().then(() => cb && cb());
    return {finished: done, ready: done, updateCallbackDone: done, skipTransition() {}};
  },
  open() { return this; },
  close() {},
  write(...s) { N.write(s.join('')); },
  writeln(...s) { N.write(s.join('') + '\n'); },
});

class Range {
  constructor() { this.startContainer = document; this.startOffset = 0; this.endContainer = document; this.endOffset = 0; this.collapsed = true; }
  setStart(n, o) { this.startContainer = n; this.startOffset = o; }
  setEnd(n, o) { this.endContainer = n; this.endOffset = o; }
  setStartBefore() {} setStartAfter() {} setEndBefore() {} setEndAfter() {}
  selectNode(n) { this.startContainer = this.endContainer = n; }
  selectNodeContents(n) { this.startContainer = this.endContainer = n; }
  collapse() {}
  cloneRange() { return Object.assign(new Range(), this); }
  cloneContents() { return document.createDocumentFragment(); }
  deleteContents() {}
  extractContents() { return document.createDocumentFragment(); }
  insertNode(n) { if (this.startContainer && this.startContainer !== document) this.startContainer.insertBefore(n, this.startContainer.firstChild); }
  surroundContents() {}
  get commonAncestorContainer() { return this.startContainer; }
  getBoundingClientRect() { return this.startContainer && this.startContainer[ID] && N.type(this.startContainer[ID]) === 1 ? this.startContainer.getBoundingClientRect() : new DOMRect(); }
  getClientRects() { return []; }
  createContextualFragment(html) { const f = document.createDocumentFragment(); N.setHTML(f[ID], str(html)); return f; }
  toString() { return ''; }
  detach() {}
}
G.Range = Range;
const selection = {rangeCount: 0, isCollapsed: true, type: 'None', anchorNode: null, focusNode: null,
  removeAllRanges() {}, addRange() {}, getRangeAt() { return new Range(); }, collapse() {}, selectAllChildren() {},
  toString() { return ''; }, empty() {}, setBaseAndExtent() {}, containsNode() { return false; }};

class TreeWalker {
  constructor(root, what, filter) { this.root = root; this.whatToShow = what === undefined ? 0xFFFFFFFF : what >>> 0; this.filter = filter || null; this.currentNode = root; }
  _ok(n) {
    const t = n.nodeType;
    if (!(this.whatToShow & (1 << (t - 1)))) return 3;
    if (!this.filter) return 1;
    const f = typeof this.filter === 'function' ? this.filter : this.filter.acceptNode.bind(this.filter);
    return f(n);
  }
  nextNode() {
    let n = this.currentNode;
    for (;;) {
      let next = n.firstChild;
      if (!next) {
        let x = n;
        while (x && x !== this.root && !x.nextSibling) x = x.parentNode;
        next = x && x !== this.root ? x.nextSibling : null;
      }
      if (!next) return null;
      n = next;
      if (this._ok(n) === 1) { this.currentNode = n; return n; }
    }
  }
  parentNode() { let n = this.currentNode; while (n && n !== this.root) { n = n.parentNode; if (n && this._ok(n) === 1) { this.currentNode = n; return n; } } return null; }
  firstChild() { for (let n = this.currentNode.firstChild; n; n = n.nextSibling) if (this._ok(n) === 1) { this.currentNode = n; return n; } return null; }
  lastChild() { for (let n = this.currentNode.lastChild; n; n = n.previousSibling) if (this._ok(n) === 1) { this.currentNode = n; return n; } return null; }
  nextSibling() { for (let n = this.currentNode.nextSibling; n; n = n.nextSibling) if (this._ok(n) === 1) { this.currentNode = n; return n; } return null; }
  previousSibling() { for (let n = this.currentNode.previousSibling; n; n = n.previousSibling) if (this._ok(n) === 1) { this.currentNode = n; return n; } return null; }
  previousNode() { return this.parentNode(); }
}
G.NodeFilter = {FILTER_ACCEPT: 1, FILTER_REJECT: 2, FILTER_SKIP: 3, SHOW_ALL: 0xFFFFFFFF, SHOW_ELEMENT: 1, SHOW_ATTRIBUTE: 2,
  SHOW_TEXT: 4, SHOW_CDATA_SECTION: 8, SHOW_PROCESSING_INSTRUCTION: 64, SHOW_COMMENT: 128, SHOW_DOCUMENT: 256, SHOW_DOCUMENT_FRAGMENT: 1024};

/* a separate little document (DOMParser, createHTMLDocument): a fragment with the same methods */
function looseDocument(html) {
  const f = N.createFrag();
  N.setHTML(f, str(html));
  const root = wrap(f);
  const q = sel => wrap(N.query(f, sel, false));
  return {
    nodeType: 9, documentElement: root, get body() { return q('body') || root; }, get head() { return q('head'); },
    get title() { const t = q('title'); return t ? t.textContent : ''; }, set title(v) {},
    querySelector: s => root.querySelector(s), querySelectorAll: s => root.querySelectorAll(s),
    getElementById: id => root.querySelector('#' + cssEscape(str(id))), getElementsByTagName: n => root.getElementsByTagName(n),
    getElementsByClassName: n => root.getElementsByClassName(n), createElement: n => document.createElement(n),
    createTextNode: s => document.createTextNode(s), createDocumentFragment: () => document.createDocumentFragment(),
    get children() { return root.children; }, get childNodes() { return root.childNodes; }, get textContent() { return root.textContent; },
    importNode: (n, d) => n.cloneNode(d), adoptNode: n => n,
  };
}
const implementation = {
  createHTMLDocument(title) { return looseDocument('<title>' + str(title) + '</title>'); },
  createDocument() { return looseDocument(''); },
  createDocumentType() { return null; },
  hasFeature() { return true; },
};
G.DOMParser = class DOMParser { parseFromString(s, type) { return looseDocument(s); } };
G.XMLSerializer = class XMLSerializer { serializeToString(n) { return n && n[ID] ? N.html(n[ID], true) : ''; } };
G.Image = function Image(w, h) { const e = document.createElement('img'); if (w !== undefined) e.width = w; if (h !== undefined) e.height = h; return e; };
G.Option = function Option(text, value, defSel, sel) {
  const o = document.createElement('option');
  if (text !== undefined) o.text = text;
  if (value !== undefined) o.value = value;
  if (defSel) o.defaultSelected = true;
  if (sel) o.selected = true;
  return o;
};

/* --- URL ------------------------------------------------------------------------------------- */
const enc = s => encodeURIComponent(s).replace(/%20/g, '+').replace(/[!'()~]/g, c => '%' + c.charCodeAt(0).toString(16).toUpperCase());
const dec = s => { try { return decodeURIComponent(s.replace(/\+/g, ' ')); } catch (_) { return s; } };
class URLSearchParams {
  constructor(init) {
    this._l = [];
    this._url = null;
    if (init === undefined || init === null) return;
    if (typeof init === 'object' && typeof init[Symbol.iterator] === 'function') { for (const [k, v] of init) this._l.push([str(k), str(v)]); return; }
    if (typeof init === 'object') { for (const k of Object.keys(init)) this._l.push([k, str(init[k])]); return; }
    this._parse(str(init));
  }
  _parse(s) {
    this._l = [];
    if (s[0] === '?') s = s.slice(1);
    for (const part of s.split('&')) {
      if (!part) continue;
      const i = part.indexOf('=');
      this._l.push(i < 0 ? [dec(part), ''] : [dec(part.slice(0, i)), dec(part.slice(i + 1))]);
    }
  }
  _changed() { if (this._url) { const s = this.toString(); this._url._search = s ? '?' + s : ''; } }
  get size() { return this._l.length; }
  append(k, v) { this._l.push([str(k), str(v)]); this._changed(); }
  delete(k, v) { k = str(k); this._l = this._l.filter(([a, b]) => a !== k || (v !== undefined && b !== str(v))); this._changed(); }
  get(k) { k = str(k); const e = this._l.find(([a]) => a === k); return e ? e[1] : null; }
  getAll(k) { k = str(k); return this._l.filter(([a]) => a === k).map(e => e[1]); }
  has(k, v) { k = str(k); return this._l.some(([a, b]) => a === k && (v === undefined || b === str(v))); }
  set(k, v) {
    k = str(k); v = str(v);
    const i = this._l.findIndex(([a]) => a === k);
    if (i < 0) this._l.push([k, v]);
    else { this._l[i][1] = v; this._l = this._l.filter(([a], j) => a !== k || j === i); }
    this._changed();
  }
  sort() { this._l.sort((a, b) => a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0); this._changed(); }
  forEach(fn, self) { for (const [k, v] of this._l) fn.call(self, v, k, this); }
  keys() { return this._l.map(e => e[0])[Symbol.iterator](); }
  values() { return this._l.map(e => e[1])[Symbol.iterator](); }
  entries() { return this._l.map(e => [e[0], e[1]])[Symbol.iterator](); }
  [Symbol.iterator]() { return this.entries(); }
  toString() { return this._l.map(([k, v]) => enc(k) + '=' + enc(v)).join('&'); }
}
G.URLSearchParams = URLSearchParams;
const URL_RE = /^([a-zA-Z][a-zA-Z0-9+.-]*:)(?:\/\/(?:([^:@\/?#]*)(?::([^@\/?#]*))?@)?(\[[^\]]*\]|[^:\/?#]*)(?::(\d*))?)?([^?#]*)(\?[^#]*)?(#.*)?$/;
const DEFAULT_PORT = {'http:': '80', 'https:': '443', 'ws:': '80', 'wss:': '443', 'ftp:': '21'};
class URL {
  constructor(url, base) {
    url = str(url).trim();
    let abs;
    if (base !== undefined) {
      const b = base instanceof URL ? base.href : new URL(base).href;
      abs = N.resolve(url, b);
    } else {
      if (!/^[a-zA-Z][a-zA-Z0-9+.-]*:/.test(url)) throw new TypeError('Invalid URL: ' + url);
      abs = /^https?:\/\/|^file:/i.test(url) ? N.resolve(url, url) : url;
    }
    const m = URL_RE.exec(abs);
    if (!m) throw new TypeError('Invalid URL: ' + url);
    this._protocol = m[1].toLowerCase();
    this._user = m[2] || '';
    this._pass = m[3] || '';
    this._host = (m[4] || '').toLowerCase();
    this._port = m[5] && m[5] !== DEFAULT_PORT[this._protocol] ? m[5] : '';
    this._special = m[4] !== undefined;
    this._path = m[6] || (this._special ? '/' : '');
    this._search = m[7] && m[7] !== '?' ? m[7] : '';
    this._hash = m[8] && m[8] !== '#' ? m[8] : '';
    this._params = null;
  }
  static canParse(u, b) { try { new URL(u, b); return true; } catch (_) { return false; } }
  static parse(u, b) { try { return new URL(u, b); } catch (_) { return null; } }
  static createObjectURL() { return 'blob:' + location.origin + '/' + crypto.randomUUID(); }
  static revokeObjectURL() {}
  get protocol() { return this._protocol; }
  set protocol(v) { v = str(v).replace(/:?$/, ':').toLowerCase(); if (/^[a-z][a-z0-9+.-]*:$/.test(v)) this._protocol = v; }
  get username() { return this._user; } set username(v) { this._user = str(v); }
  get password() { return this._pass; } set password(v) { this._pass = str(v); }
  get hostname() { return this._host; } set hostname(v) { this._host = str(v).toLowerCase(); }
  get port() { return this._port; } set port(v) { v = str(v); this._port = v === DEFAULT_PORT[this._protocol] ? '' : v.replace(/\D/g, ''); }
  get host() { return this._host + (this._port ? ':' + this._port : ''); }
  set host(v) { const m = /^([^:]*)(?::(\d*))?$/.exec(str(v)); if (m) { this._host = m[1].toLowerCase(); this.port = m[2] || ''; } }
  get origin() { return this._special && /^(https?|wss?|ftp|file):$/.test(this._protocol) ? (this._protocol === 'file:' ? 'null' : this._protocol + '//' + this.host) : 'null'; }
  get pathname() { return this._path; }
  set pathname(v) { v = str(v); this._path = this._special && v[0] !== '/' ? '/' + v : v; }
  get search() { return this._search; }
  set search(v) { v = str(v); this._search = v && v !== '?' ? (v[0] === '?' ? v : '?' + v) : ''; if (this._params) this._params._parse(this._search); }
  get searchParams() { if (!this._params) { this._params = new URLSearchParams(this._search); this._params._url = this; } return this._params; }
  get hash() { return this._hash; }
  set hash(v) { v = str(v); this._hash = v && v !== '#' ? (v[0] === '#' ? v : '#' + v) : ''; }
  get href() {
    const auth = this._user ? this._user + (this._pass ? ':' + this._pass : '') + '@' : '';
    return this._protocol + (this._special ? '//' + auth + this.host : '') + this._path + this._search + this._hash;
  }
  set href(v) { const u = new URL(v); Object.assign(this, u); }
  toString() { return this.href; }
  toJSON() { return this.href; }
}
G.URL = URL;
G.webkitURL = URL;

/* location and history */
const location = Object.create(null);
let historyState = null;
const here = () => new URL(N.url());
Object.defineProperties(location, {
  href: {get: () => N.url(), set: v => go(str(v)), enumerable: true},
  protocol: {get: () => here().protocol, set: v => { const u = here(); u.protocol = v; go(u.href); }},
  host: {get: () => here().host, set: v => { const u = here(); u.host = v; go(u.href); }},
  hostname: {get: () => here().hostname, set: v => { const u = here(); u.hostname = v; go(u.href); }},
  port: {get: () => here().port, set: v => { const u = here(); u.port = v; go(u.href); }},
  pathname: {get: () => here().pathname, set: v => { const u = here(); u.pathname = v; go(u.href); }},
  search: {get: () => here().search, set: v => { const u = here(); u.search = v; go(u.href); }},
  hash: {get: () => here().hash, set: v => { const u = here(); u.hash = v; go(u.href); }},
  origin: {get: () => here().origin},
  ancestorOrigins: {get: () => []},
  assign: {value: v => go(str(v))},
  replace: {value: v => go(str(v), true)},
  reload: {value: () => N.nav(N.url(), true)},
  toString: {value: () => N.url()},
  valueOf: {value: () => location},
  [Symbol.toPrimitive]: {value: () => N.url()},
});
function go(url, replace) {
  const target = N.resolve(url, N.url());
  const a = here(), b = new URL(target);
  if (a.href.replace(/#.*$/, '') === b.href.replace(/#.*$/, '') && b.hash !== a.hash && /#/.test(url)) {
    const old = a.href;                                   /* only the #part: no loading */
    N.setUrl(target);
    const el = b.hash ? document.getElementById(dec(b.hash.slice(1))) : null;
    if (el) el.scrollIntoView();
    setTimeout(() => dispatch(G, new HashChangeEvent('hashchange', {oldURL: old, newURL: target})), 0);
    return;
  }
  N.nav(target, !!replace);
}
const history = {
  get length() { return 1; },
  get state() { return historyState; },
  scrollRestoration: 'auto',
  pushState(state, title, url) { historyState = state === undefined ? null : state; if (url !== undefined && url !== null) N.setUrl(N.resolve(str(url), N.url())); },
  replaceState(state, title, url) { historyState = state === undefined ? null : state; if (url !== undefined && url !== null) N.setUrl(N.resolve(str(url), N.url())); },
  back() {}, forward() {}, go() {},
};

/* --- Timers and animation frames ---------------------------------------------------------------- */
let timerSeq = 0, rafSeq = 0, lastRaf = -100;
const timers = new Map(), rafs = new Map();
const toFn = fn => typeof fn === 'function' ? fn : () => (0, eval)(str(fn));
G.setTimeout = (fn, ms, ...args) => { const id = ++timerSeq; timers.set(id, {fn: toFn(fn), args, at: N.now() + Math.max(0, +ms || 0), every: 0}); return id; };
G.setInterval = (fn, ms, ...args) => { const id = ++timerSeq; const every = Math.max(16, +ms || 0); timers.set(id, {fn: toFn(fn), args, at: N.now() + every, every}); return id; };
G.clearTimeout = G.clearInterval = id => { timers.delete(+id); };
G.requestAnimationFrame = fn => { const id = ++rafSeq; rafs.set(id, fn); return id; };
G.cancelAnimationFrame = id => { rafs.delete(+id); };
G.requestIdleCallback = (fn, o) => setTimeout(() => fn({didTimeout: false, timeRemaining: () => 8}), 1);
G.cancelIdleCallback = id => clearTimeout(id);
if (typeof G.queueMicrotask !== 'function') G.queueMicrotask = fn => { Promise.resolve().then(fn); };
G.setImmediate = (fn, ...a) => setTimeout(fn, 0, ...a);
G.clearImmediate = id => clearTimeout(id);

/* the time limit stopped the timer that was running (that cannot be caught in JavaScript):
   an interval would freeze us again and again, so it ends */
let runningTimer = 0;
function stopRunning() {
  const t = timers.get(runningTimer);
  if (t && t.every) timers.delete(runningTimer);
  runningTimer = 0;
}
function tick(now) {
  /* every callback gets its own time limit; after about 50 ms the rest waits for the next round (the window stays responsive) */
  const start = N.now();
  let busy = false;
  for (let ran = 0; ran < 200; ran++) {
    let best = null, bestId = 0;
    for (const [id, t] of timers) if (t.at <= now && (!best || t.at < best.at)) { best = t; bestId = id; }
    if (!best) break;
    if (ran && N.now() - start > 50) { busy = true; break; }
    if (best.every) { best.at += best.every; if (best.at <= now) best.at = now + best.every; }
    else timers.delete(bestId);
    N.slice(0);
    runningTimer = bestId;
    try { best.fn.apply(G, best.args); } catch (e) { report(e); }
    runningTimer = 0;
  }
  if (rafs.size && now - lastRaf >= 16 && !busy) {
    lastRaf = now;
    const fns = [...rafs.values()];
    rafs.clear();
    for (const fn of fns) { N.slice(0); try { fn(now); } catch (e) { report(e); } }
  }
  if (!busy) ioCheck();
  if (busy) return 0;
  let next = Infinity;
  if (ioActive.size) next = ioSoon ? 0 : 250;
  for (const t of timers.values()) next = Math.min(next, t.at - now);
  if (rafs.size) next = Math.min(next, 16);
  return next === Infinity ? -1 : Math.max(0, next);
}

/* --- Observers ---------------------------------------------------------------------------------- */
G.MutationObserver = class MutationObserver { constructor(cb) { this._cb = cb; } observe() {} disconnect() {} takeRecords() { return []; } };
G.WebKitMutationObserver = G.MutationObserver;
/* IntersectionObserver: what is in the window (plus rootMargin) counts as visible, checked from the last layout
   when the page scrolls, the window changes or every half second. Pages start video players, adverts and
   pictures only for what is seen, so telling them "everything is visible" made them build all of it at once.
   (A root element is treated like the window: our boxes do not scroll on their own.) */
const ioActive = new Set();
let ioView = '', ioAt = 0, ioSoon = false;
function ioMargin(m) {
  const p = String(m || '0px').trim().split(/\s+/).map(v => { const n = parseFloat(v) || 0; return {n, pc: /%$/.test(v)}; });
  while (p.length < 4) p.push(p[p.length === 3 ? 1 : p.length === 2 ? 0 : 0]);
  return p;                                       /* top right bottom left */
}
function ioCheck() {
  if (!ioActive.size) return;
  const v = N.view(), key = v.join(','), now = N.now();
  if (!ioSoon && key === ioView && now - ioAt < 500) return;
  ioView = key; ioAt = now; ioSoon = false;
  for (const o of [...ioActive]) o._check(v, now);
}
G.IntersectionObserver = class IntersectionObserver {
  constructor(cb, opts) {
    this._cb = cb; this._els = new Map();
    this.root = (opts && opts.root) || null;
    this.rootMargin = (opts && opts.rootMargin) || '0px';
    const t = opts && opts.threshold;
    this.thresholds = (Array.isArray(t) ? t : [t || 0]).map(Number).sort((a, b) => a - b);
    this._m = ioMargin(this.rootMargin);
  }
  observe(el) {
    if (!el || this._els.has(el)) return;
    this._els.set(el, -1);                        /* -1: not reported yet (the first check always reports) */
    ioActive.add(this); ioSoon = true;
  }
  unobserve(el) { this._els.delete(el); if (!this._els.size) ioActive.delete(this); }
  disconnect() { this._els.clear(); ioActive.delete(this); }
  takeRecords() { return []; }
  _check(v, now) {
    const [vw, vh, sy] = v, m = this._m;
    const px = (k, base) => m[k].pc ? m[k].n * base / 100 : m[k].n;
    const top = sy - px(0, vh), right = vw + px(1, vw), bottom = sy + vh + px(2, vh), left = -px(3, vw);
    const entries = [];
    for (const [el, was] of this._els) {
      const r = N.rect(el[ID], 1);                /* 1: the last layout is good enough here */
      const shown = r[2] || r[3] || r[0] || r[1];
      const x0 = Math.max(left, r[0]), y0 = Math.max(top, r[1]);
      const x1 = Math.min(right, r[0] + r[2]), y1 = Math.min(bottom, r[1] + r[3]);
      const hit = !!shown && x1 >= x0 && y1 >= y0;
      const area = r[2] * r[3];
      const ratio = !hit ? 0 : area ? Math.min(1, (x1 - x0) * (y1 - y0) / area) : 1;
      let level = hit ? 1 : 0;                      /* how many thresholds are reached */
      if (hit) for (const t of this.thresholds) if (t > 0 && ratio >= t) level++;
      if (level === was) continue;
      this._els.set(el, level);
      const b = new DOMRect(r[0], r[1] - sy, r[2], r[3]);
      const ir = hit ? new DOMRect(x0, y0 - sy, x1 - x0, y1 - y0) : new DOMRect(0, 0, 0, 0);
      entries.push({target: el, isIntersecting: hit, intersectionRatio: ratio, boundingClientRect: b, intersectionRect: ir,
                    rootBounds: new DOMRect(left, top - sy, right - left, bottom - top), time: now, isVisible: hit});
    }
    if (entries.length) { N.slice(0); try { this._cb(entries, this); } catch (e) { report(e); } }
  }
};
G.ResizeObserver = class ResizeObserver {
  constructor(cb) { this._cb = cb; this._els = new Set(); }
  observe(el) {
    this._els.add(el);
    setTimeout(() => {
      if (!this._els.has(el)) return;
      const r = el.getBoundingClientRect();
      const size = [{inlineSize: r.width, blockSize: r.height}];
      try { this._cb([{target: el, contentRect: new DOMRect(0, 0, r.width, r.height), borderBoxSize: size, contentBoxSize: size, devicePixelContentBoxSize: size}], this); } catch (e) { report(e); }
    }, 0);
  }
  unobserve(el) { this._els.delete(el); }
  disconnect() { this._els.clear(); }
};
G.PerformanceObserver = class PerformanceObserver { constructor() {} observe() {} disconnect() {} takeRecords() { return []; } };
G.PerformanceObserver.supportedEntryTypes = [];
G.ReportingObserver = class ReportingObserver { observe() {} disconnect() {} };

/* --- fetch and XMLHttpRequest ------------------------------------------------------------------- */
const pending = new Map();
function http(method, url, headers, body, cb) {
  /* scripts may read another site's answer only if that site allows it (CORS); no cookies go there */
  const target = new URL(url, N.url());
  if (!/^https?:$/.test(target.protocol)) { setTimeout(() => cb(0, '', '', target.href, 'Unsupported address'), 0); return 0; }
  const same = target.origin === location.origin;
  let h = '';
  for (const [k, v] of headers) if (!/[\r\n]/.test(k + v) && !/^(host|cookie|content-length|connection|transfer-encoding|origin|referer)$/i.test(k)) h += k + ': ' + v + '\r\n';
  if (!same) h += 'Origin: ' + location.origin + '\r\n';
  const id = N.http(method, target.href, h, body === undefined ? null : body, same);
  if (!id) { setTimeout(() => cb(0, '', '', target.href, 'Too many requests'), 0); return 0; }
  pending.set(id, (status, hdrs, text, finalUrl, err) => {
    if (!err && !same) {
      const m = /^access-control-allow-origin:\s*(.*)$/im.exec(hdrs);
      const allow = m ? m[1].trim() : '';
      if (allow !== '*' && allow !== location.origin) { err = 'The other site does not allow this page to read it (CORS)'; status = 0; text = ''; hdrs = ''; }
    }
    cb(status, hdrs, text, finalUrl, err);
  });
  return id;
}
function httpDone(id, status, hdrs, text, url, err) {
  const cb = pending.get(id);
  pending.delete(id);
  if (cb) cb(status, hdrs, text, url, err);
}

class Headers {
  constructor(init) {
    this._m = new Map();
    if (!init) return;
    if (init instanceof Headers) init.forEach((v, k) => this.append(k, v));
    else if (Array.isArray(init) || typeof init[Symbol.iterator] === 'function') for (const [k, v] of init) this.append(k, v);
    else for (const k of Object.keys(init)) this.append(k, init[k]);
  }
  append(k, v) { k = str(k).toLowerCase(); const o = this._m.get(k); this._m.set(k, o === undefined ? str(v) : o + ', ' + str(v)); }
  set(k, v) { this._m.set(str(k).toLowerCase(), str(v)); }
  get(k) { const v = this._m.get(str(k).toLowerCase()); return v === undefined ? null : v; }
  has(k) { return this._m.has(str(k).toLowerCase()); }
  delete(k) { this._m.delete(str(k).toLowerCase()); }
  getSetCookie() { return []; }
  forEach(fn, self) { for (const [k, v] of [...this._m].sort()) fn.call(self, v, k, this); }
  keys() { return [...this._m.keys()].sort()[Symbol.iterator](); }
  values() { return [...this._m].sort().map(e => e[1])[Symbol.iterator](); }
  entries() { return [...this._m].sort()[Symbol.iterator](); }
  [Symbol.iterator]() { return this.entries(); }
}
G.Headers = Headers;
const parseHeaders = s => {
  const h = new Headers();
  for (const line of str(s).split('\r\n')) { const i = line.indexOf(':'); if (i > 0) h.append(line.slice(0, i).trim(), line.slice(i + 1).trim()); }
  return h;
};
const utf8 = s => { const b = unescape(encodeURIComponent(s)); const a = new Uint8Array(b.length); for (let i = 0; i < b.length; i++) a[i] = b.charCodeAt(i); return a; };
const fromUtf8 = a => { let s = ''; for (let i = 0; i < a.length; i += 8192) s += String.fromCharCode.apply(null, a.subarray(i, i + 8192)); try { return decodeURIComponent(escape(s)); } catch (_) { return s; } };

class Blob {
  constructor(parts, opts) {
    this._s = (parts || []).map(p => p instanceof Blob ? p._s : p instanceof ArrayBuffer ? fromUtf8(new Uint8Array(p)) : ArrayBuffer.isView(p) ? fromUtf8(new Uint8Array(p.buffer, p.byteOffset, p.byteLength)) : str(p)).join('');
    this.type = opts && opts.type ? str(opts.type).toLowerCase() : '';
  }
  get size() { return utf8(this._s).length; }
  text() { return Promise.resolve(this._s); }
  arrayBuffer() { return Promise.resolve(utf8(this._s).buffer); }
  bytes() { return Promise.resolve(utf8(this._s)); }
  slice(a, b, type) { const x = new Blob([this._s.slice(a, b)]); x.type = type || ''; return x; }
  stream() { return null; }
}
class File extends Blob { constructor(parts, name, opts) { super(parts, opts); this.name = str(name); this.lastModified = Date.now(); } }
G.Blob = Blob;
G.File = File;
G.FileReader = class FileReader extends EventTarget {
  constructor() { super(); this.result = null; this.readyState = 0; this.error = null; }
  _done(v) { setTimeout(() => { this.result = v; this.readyState = 2; const e = new ProgressEvent('load'); dispatch(this, e); dispatch(this, new ProgressEvent('loadend')); }, 0); }
  readAsText(b) { this._done(b._s); }
  readAsDataURL(b) { this._done('data:' + (b.type || 'application/octet-stream') + ';base64,' + btoa(unescape(encodeURIComponent(b._s)))); }
  readAsArrayBuffer(b) { this._done(utf8(b._s).buffer); }
  readAsBinaryString(b) { this._done(unescape(encodeURIComponent(b._s))); }
  abort() {}
};

class FormData {
  constructor(form) {
    this._l = [];
    if (!form || !form[ID]) return;
    for (const el of form.elements) {
      const name = el.getAttribute('name');
      if (!name || el.disabled) continue;
      const t = el.type;
      if ((t === 'checkbox' || t === 'radio') && !el.checked) continue;
      if (t === 'submit' || t === 'button' || t === 'reset' || t === 'image' || t === 'file' || t === 'fieldset') continue;
      if (t === 'select-multiple') { for (const o of el.selectedOptions) this._l.push([name, o.value]); continue; }
      this._l.push([name, el.value]);
    }
  }
  append(k, v) { this._l.push([str(k), v instanceof Blob ? v : str(v)]); }
  set(k, v) { this.delete(k); this.append(k, v); }
  get(k) { const e = this._l.find(x => x[0] === str(k)); return e ? e[1] : null; }
  getAll(k) { return this._l.filter(x => x[0] === str(k)).map(x => x[1]); }
  has(k) { return this._l.some(x => x[0] === str(k)); }
  delete(k) { this._l = this._l.filter(x => x[0] !== str(k)); }
  forEach(fn, self) { for (const [k, v] of this._l) fn.call(self, v, k, this); }
  keys() { return this._l.map(e => e[0])[Symbol.iterator](); }
  values() { return this._l.map(e => e[1])[Symbol.iterator](); }
  entries() { return this._l.map(e => [e[0], e[1]])[Symbol.iterator](); }
  [Symbol.iterator]() { return this.entries(); }
}
G.FormData = FormData;

function bodyOf(body, headers) {
  if (body === undefined || body === null) return undefined;
  if (typeof body === 'string') { if (!headers.has('content-type')) headers.set('content-type', 'text/plain;charset=UTF-8'); return body; }
  if (body instanceof URLSearchParams) { if (!headers.has('content-type')) headers.set('content-type', 'application/x-www-form-urlencoded;charset=UTF-8'); return body.toString(); }
  if (body instanceof FormData) {
    if (!headers.has('content-type')) headers.set('content-type', 'application/x-www-form-urlencoded;charset=UTF-8');
    return [...body].map(([k, v]) => enc(k) + '=' + enc(v instanceof Blob ? v._s : v)).join('&');
  }
  if (body instanceof Blob) { if (body.type && !headers.has('content-type')) headers.set('content-type', body.type); return body._s; }
  if (body instanceof ArrayBuffer) return fromUtf8(new Uint8Array(body));
  if (ArrayBuffer.isView(body)) return fromUtf8(new Uint8Array(body.buffer, body.byteOffset, body.byteLength));
  return str(body);
}

class Response {
  constructor(body, init) {
    init = init || {};
    this._text = body === undefined || body === null ? '' : body instanceof Blob ? body._s : str(body);
    this.status = init.status === undefined ? 200 : init.status;
    this.statusText = str(init.statusText);
    this.headers = init.headers instanceof Headers ? init.headers : new Headers(init.headers);
    this.ok = this.status >= 200 && this.status < 300;
    this.url = str(init.url);
    this.redirected = false;
    this.type = 'basic';
    this.bodyUsed = false;
  }
  _use() { if (this.bodyUsed) return Promise.reject(new TypeError('Body has already been used')); this.bodyUsed = true; return Promise.resolve(this._text); }
  text() { return this._use(); }
  json() { return this._use().then(t => JSON.parse(t)); }
  blob() { return this._use().then(t => new Blob([t], {type: this.headers.get('content-type') || ''})); }
  arrayBuffer() { return this._use().then(t => utf8(t).buffer); }
  bytes() { return this._use().then(t => utf8(t)); }
  formData() { return this._use().then(t => { const f = new FormData(); for (const [k, v] of new URLSearchParams(t)) f.append(k, v); return f; }); }
  clone() { return new Response(this._text, {status: this.status, statusText: this.statusText, headers: this.headers, url: this.url}); }
  get body() { return null; }
  static json(data, init) { const r = new Response(JSON.stringify(data), init); r.headers.set('content-type', 'application/json'); return r; }
  static error() { const r = new Response(null, {status: 0}); r.type = 'error'; return r; }
  static redirect(url, status) { return new Response(null, {status: status || 302, headers: {location: url}}); }
}
G.Response = Response;
class Request {
  constructor(input, init) {
    init = init || {};
    if (input instanceof Request) { Object.assign(this, input); this.headers = new Headers(input.headers); }
    else { this.url = new URL(str(input), N.url()).href; this.method = 'GET'; this.headers = new Headers(); this._body = undefined; }
    if (init.method) this.method = str(init.method).toUpperCase();
    if (init.headers) this.headers = new Headers(init.headers);
    if (init.body !== undefined) this._body = init.body;
    this.signal = init.signal || this.signal || null;
    this.credentials = init.credentials || 'same-origin';
    this.mode = init.mode || 'cors';
    this.cache = init.cache || 'default';
    this.redirect = 'follow';
    this.referrer = 'about:client';
    this.bodyUsed = false;
  }
  clone() { return new Request(this); }
  text() { return Promise.resolve(str(bodyOf(this._body, new Headers()))); }
  json() { return this.text().then(JSON.parse); }
}
G.Request = Request;

class AbortSignal extends EventTarget {
  constructor() { super(); this.aborted = false; this.reason = undefined; this.onabort = null; }
  throwIfAborted() { if (this.aborted) throw this.reason; }
  static abort(reason) { const c = new AbortController(); c.abort(reason); return c.signal; }
  static timeout(ms) { const c = new AbortController(); setTimeout(() => c.abort(new DOMException('The operation timed out', 'TimeoutError')), ms); return c.signal; }
  static any(signals) { const c = new AbortController(); for (const s of signals) { if (s.aborted) { c.abort(s.reason); break; } s.addEventListener('abort', () => c.abort(s.reason)); } return c.signal; }
}
class AbortController {
  constructor() { this.signal = new AbortSignal(); }
  abort(reason) {
    const s = this.signal;
    if (s.aborted) return;
    s.aborted = true;
    s.reason = reason === undefined ? new DOMException('This operation was aborted', 'AbortError') : reason;
    dispatch(s, new Event('abort'));
  }
}
G.AbortSignal = AbortSignal;
G.AbortController = AbortController;

G.fetch = function fetch(input, init) {
  return new Promise((resolve, reject) => {
    let req;
    try { req = new Request(input, init); } catch (e) { reject(e); return; }
    if (req.signal && req.signal.aborted) { reject(req.signal.reason); return; }
    const headers = new Headers(req.headers);
    const body = bodyOf(req._body, headers);
    let done = false;
    const id = http(req.method, req.url, headers, body, (status, hdrs, text, url, err) => {
      if (done) return;
      done = true;
      if (err) { reject(new TypeError('Failed to fetch: ' + err)); return; }
      const r = new Response(text, {status, headers: parseHeaders(hdrs), url});
      r.redirected = url !== req.url;
      resolve(r);
    });
    if (req.signal) req.signal.addEventListener('abort', () => { if (done) return; done = true; if (id) { N.abort(id); pending.delete(id); } reject(req.signal.reason); });
  });
};

const XHR_EVENTS = ['readystatechange', 'load', 'error', 'abort', 'loadend', 'loadstart', 'progress', 'timeout'];
G.XMLHttpRequest = class XMLHttpRequest extends EventTarget {
  constructor() {
    super();
    this.readyState = 0; this.status = 0; this.statusText = ''; this.responseText = ''; this.responseURL = '';
    this.responseType = ''; this.timeout = 0; this.withCredentials = false; this._h = new Headers(); this._rh = '';
    this.upload = new EventTarget();
    for (const e of XHR_EVENTS) this['on' + e] = null;
  }
  open(method, url) { this._method = str(method).toUpperCase(); this._url = new URL(str(url), N.url()).href; this.readyState = 1; this._id = 0; this._fire('readystatechange'); }
  setRequestHeader(k, v) { this._h.append(k, v); }
  overrideMimeType() {}
  _fire(type) { dispatch(this, type === 'readystatechange' ? new Event(type) : new ProgressEvent(type)); }
  send(body) {
    if (this.readyState !== 1) throw new DOMException('The object is in an invalid state', 'InvalidStateError');
    const b = this._method === 'GET' || this._method === 'HEAD' ? undefined : bodyOf(body, this._h);
    this._fire('loadstart');
    this._id = http(this._method, this._url, this._h, b, (status, hdrs, text, url, err) => {
      this._id = 0;
      if (this.readyState === 0) return;
      if (err) { this.readyState = 4; this.status = 0; this._fire('readystatechange'); this._fire('error'); this._fire('loadend'); return; }
      this.status = status; this.statusText = status === 200 ? 'OK' : ''; this._rh = hdrs; this.responseURL = url;
      this.readyState = 2; this._fire('readystatechange');
      this.responseText = text;
      this.readyState = 3; this._fire('readystatechange');
      this.readyState = 4; this._fire('readystatechange');
      this._fire('load'); this._fire('loadend');
    });
    if (this.timeout > 0) setTimeout(() => { if (this._id) { N.abort(this._id); pending.delete(this._id); this._id = 0; this.readyState = 4; this._fire('readystatechange'); this._fire('timeout'); this._fire('loadend'); } }, this.timeout);
  }
  abort() { if (this._id) { N.abort(this._id); pending.delete(this._id); this._id = 0; this.readyState = 0; this._fire('abort'); this._fire('loadend'); } }
  get response() {
    if (this.readyState !== 4) return this.responseType === '' || this.responseType === 'text' ? '' : null;
    if (this.responseType === 'json') { try { return JSON.parse(this.responseText); } catch (_) { return null; } }
    if (this.responseType === 'arraybuffer') return utf8(this.responseText).buffer;
    if (this.responseType === 'blob') return new Blob([this.responseText]);
    if (this.responseType === 'document') return looseDocument(this.responseText);
    return this.responseText;
  }
  get responseXML() { return this.responseType === 'document' ? this.response : null; }
  getResponseHeader(k) { return parseHeaders(this._rh).get(k); }
  getAllResponseHeaders() { return this._rh; }
};
Object.assign(G.XMLHttpRequest, {UNSENT: 0, OPENED: 1, HEADERS_RECEIVED: 2, LOADING: 3, DONE: 4});
G.WebSocket = class WebSocket extends EventTarget {
  constructor(url) { super(); this.url = str(url); this.readyState = 3; setTimeout(() => { dispatch(this, new Event('error')); dispatch(this, new Event('close')); }, 0); }
  send() {} close() {}
};
G.EventSource = class EventSource extends EventTarget {
  constructor(url) { super(); this.url = str(url); this.readyState = 2; setTimeout(() => dispatch(this, new Event('error')), 0); }
  close() {}
};
G.Worker = class Worker extends EventTarget {
  constructor() { super(); throw new DOMException('Workers are not supported', 'NotSupportedError'); }
};

/* --- window ------------------------------------------------------------------------------------- */
class Storage {
  constructor() { Object.defineProperty(this, '_m', {value: new Map()}); }
  get length() { return this._m.size; }
  key(i) { return [...this._m.keys()][i] ?? null; }
  getItem(k) { const v = this._m.get(str(k)); return v === undefined ? null : v; }
  setItem(k, v) { this._m.set(str(k), str(v)); }
  removeItem(k) { this._m.delete(str(k)); }
  clear() { this._m.clear(); }
}
G.Storage = Storage;
const storage = () => new Proxy(new Storage(), {
  get(t, p) { if (typeof p === 'symbol' || p in t) { const v = t[p]; return typeof v === 'function' ? v.bind(t) : v; } return t.getItem(p) ?? undefined; },
  set(t, p, v) { t.setItem(p, v); return true; },
  deleteProperty(t, p) { t.removeItem(p); return true; },
  has(t, p) { return p in t || t._m.has(p); },
  ownKeys(t) { return [...t._m.keys()]; },
  getOwnPropertyDescriptor(t, p) { return t._m.has(p) ? {value: t._m.get(p), writable: true, enumerable: true, configurable: true} : undefined; },
});
const fonts = Object.assign(new EventTarget(), {ready: Promise.resolve(), status: 'loaded', size: 0,
  load: () => Promise.resolve([]), check: () => true, add() {}, delete() {}, clear() {}, forEach() {}, has: () => false});
G.FontFace = class FontFace { constructor(family) { this.family = family; this.status = 'loaded'; } load() { return Promise.resolve(this); } };

const b64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
G.btoa = s => {
  s = str(s);
  let out = '';
  for (let i = 0; i < s.length; i += 3) {
    const a = s.charCodeAt(i), b = s.charCodeAt(i + 1), c = s.charCodeAt(i + 2);
    if (a > 255 || b > 255 || c > 255) throw new DOMException('Invalid character', 'InvalidCharacterError');
    const n = (a << 16) | ((b || 0) << 8) | (c || 0);
    out += b64[n >> 18 & 63] + b64[n >> 12 & 63] + (i + 1 < s.length ? b64[n >> 6 & 63] : '=') + (i + 2 < s.length ? b64[n & 63] : '=');
  }
  return out;
};
G.atob = s => {
  s = str(s).replace(/[\s=]/g, '').replace(/-/g, '+').replace(/_/g, '/');
  let out = '', bits = 0, n = 0;
  for (const ch of s) {
    const v = b64.indexOf(ch);
    if (v < 0) throw new DOMException('Invalid character', 'InvalidCharacterError');
    n = (n << 6) | v; bits += 6;
    if (bits >= 8) { bits -= 8; out += String.fromCharCode((n >> bits) & 255); }
  }
  return out;
};
G.TextEncoder = class TextEncoder { get encoding() { return 'utf-8'; } encode(s) { return utf8(str(s)); } encodeInto(s, a) { const b = utf8(str(s)); a.set(b.subarray(0, a.length)); return {read: s.length, written: Math.min(b.length, a.length)}; } };
G.TextDecoder = class TextDecoder {
  constructor(label) { this.encoding = str(label || 'utf-8').toLowerCase(); }
  decode(a) {
    if (!a) return '';
    const u = a instanceof ArrayBuffer ? new Uint8Array(a) : new Uint8Array(a.buffer, a.byteOffset, a.byteLength);
    if (this.encoding !== 'utf-8' && this.encoding !== 'utf8') { let s = ''; for (const x of u) s += String.fromCharCode(x); return s; }
    return fromUtf8(u);
  }
};
const rnd = () => (Math.random() * 4294967296) >>> 0;
G.crypto = {
  getRandomValues(a) { const u = new Uint8Array(a.buffer, a.byteOffset, a.byteLength); for (let i = 0; i < u.length; i++) u[i] = rnd() & 255; return a; },
  randomUUID() { const h = [...Array(16)].map(() => rnd() & 255); h[6] = (h[6] & 15) | 64; h[8] = (h[8] & 63) | 128; const x = h.map(b => b.toString(16).padStart(2, '0')).join(''); return x.slice(0, 8) + '-' + x.slice(8, 12) + '-' + x.slice(12, 16) + '-' + x.slice(16, 20) + '-' + x.slice(20); },
  subtle: undefined,
};
if (typeof G.structuredClone !== 'function') {
  G.structuredClone = v => {
    const seen = new Map();
    const c = x => {
      if (x === null || typeof x !== 'object') return x;
      if (seen.has(x)) return seen.get(x);
      if (x instanceof Date) return new Date(x);
      if (x instanceof RegExp) return new RegExp(x);
      if (x instanceof Map) { const m = new Map(); seen.set(x, m); for (const [k, y] of x) m.set(c(k), c(y)); return m; }
      if (x instanceof Set) { const s = new Set(); seen.set(x, s); for (const y of x) s.add(c(y)); return s; }
      if (ArrayBuffer.isView(x)) return x.slice();
      const o = Array.isArray(x) ? [] : {};
      seen.set(x, o);
      for (const k of Object.keys(x)) o[k] = c(x[k]);
      return o;
    };
    return c(v);
  };
}

function fmt(a) {
  const one = (x, depth) => {
    if (typeof x === 'string') return depth ? JSON.stringify(x) : x;
    if (x === null || x === undefined || typeof x !== 'object' && typeof x !== 'function') return String(x);
    if (typeof x === 'function') return '[function ' + (x.name || 'anonymous') + ']';
    if (x instanceof Error) return x.name + ': ' + x.message;
    if (x[ID]) return x.nodeType === 1 ? '<' + x.localName + (x.id ? '#' + x.id : '') + (x.className ? '.' + String(x.className).split(/\s+/).join('.') : '') + '>' : x.nodeName;
    if (depth > 1) return Array.isArray(x) ? '[...]' : '{...}';
    try {
      if (Array.isArray(x)) return '[' + x.slice(0, 20).map(y => one(y, depth + 1)).join(', ') + (x.length > 20 ? ', ...' : '') + ']';
      const keys = Object.keys(x).slice(0, 20);
      return '{' + keys.map(k => k + ': ' + one(x[k], depth + 1)).join(', ') + '}';
    } catch (_) { return '[object]'; }
  };
  let first = a[0];
  if (typeof first === 'string' && /%[sdifoOc]/.test(first)) {
    let i = 1;
    first = first.replace(/%[sdifoOc]/g, m => m === '%c' ? (i++, '') : i < a.length ? one(a[i++], 0) : m);
    return [first, ...a.slice(i).map(x => one(x, 0))].join(' ');
  }
  return a.map(x => one(x, 0)).join(' ');
}
const counts = new Map(), times = new Map();
G.console = {
  log: (...a) => N.log(0, fmt(a)), info: (...a) => N.log(0, fmt(a)), debug: (...a) => N.log(0, fmt(a)),
  warn: (...a) => N.log(1, fmt(a)), error: (...a) => N.log(2, fmt(a)), trace: (...a) => N.log(0, fmt(a)),
  assert: (c, ...a) => { if (!c) N.log(2, 'Assertion failed: ' + fmt(a)); },
  dir: x => N.log(0, fmt([x])), dirxml: x => N.log(0, fmt([x])), table: x => N.log(0, fmt([x])),
  group: (...a) => { if (a.length) N.log(0, fmt(a)); }, groupCollapsed: (...a) => { if (a.length) N.log(0, fmt(a)); }, groupEnd() {},
  time: l => times.set(str(l || 'default'), N.now()),
  timeEnd: l => { l = str(l || 'default'); if (times.has(l)) { N.log(0, l + ': ' + (N.now() - times.get(l)).toFixed(1) + ' ms'); times.delete(l); } },
  timeLog: l => { l = str(l || 'default'); if (times.has(l)) N.log(0, l + ': ' + (N.now() - times.get(l)).toFixed(1) + ' ms'); },
  count: l => { l = str(l || 'default'); const n = (counts.get(l) || 0) + 1; counts.set(l, n); N.log(0, l + ': ' + n); },
  countReset: l => counts.delete(str(l || 'default')),
  clear() {}, profile() {}, profileEnd() {}, timeStamp() {},
};

const UA = 'Mozilla/5.0 (Colibri OS; x86_64) ColibriBrowser/1.1';
G.navigator = {
  userAgent: UA, appVersion: UA.slice(8), appName: 'Netscape', appCodeName: 'Mozilla', product: 'Gecko', productSub: '20030107',
  vendor: '', vendorSub: '', platform: 'Linux x86_64', language: 'de-DE', languages: ['de-DE', 'de', 'en'],
  cookieEnabled: true, onLine: true, hardwareConcurrency: 1, deviceMemory: 2, maxTouchPoints: 0, webdriver: false,
  doNotTrack: null, pdfViewerEnabled: false, plugins: [], mimeTypes: [],
  javaEnabled: () => false, sendBeacon: () => true, vibrate: () => false, registerProtocolHandler() {},
  clipboard: {writeText: () => Promise.resolve(), readText: () => Promise.resolve(''), write: () => Promise.resolve(), read: () => Promise.resolve([])},
  permissions: {query: () => Promise.resolve({state: 'denied', onchange: null, addEventListener() {}})},
  storage: {estimate: () => Promise.resolve({quota: 0, usage: 0}), persist: () => Promise.resolve(false), persisted: () => Promise.resolve(false)},
  connection: {effectiveType: '4g', downlink: 10, rtt: 50, saveData: false, addEventListener() {}},
  locks: {request: (name, opts, fn) => Promise.resolve((fn || opts)({name}))},
  getGamepads: () => [],
};
const view = () => N.view();
const screenObj = {get width() { return view()[0]; }, get height() { return view()[1]; }, get availWidth() { return view()[0]; },
  get availHeight() { return view()[1]; }, availLeft: 0, availTop: 0, colorDepth: 24, pixelDepth: 24,
  orientation: {type: 'landscape-primary', angle: 0, addEventListener() {}, removeEventListener() {}, lock: () => Promise.reject(new Error('no')), unlock() {}}};

/* what getComputedStyle answers for properties the engine does not track (never '', which scripts turn into NaN) */
const styleDefaults = {
  'transform': 'none', 'z-index': 'auto', 'float': 'none', 'clear': 'none', 'top': 'auto', 'left': 'auto',
  'right': 'auto', 'bottom': 'auto', 'min-width': '0px', 'min-height': '0px', 'max-width': 'none',
  'max-height': 'none', 'pointer-events': 'auto', 'direction': 'ltr', 'writing-mode': 'horizontal-tb',
  'flex-direction': 'row', 'flex-wrap': 'nowrap', 'text-align': 'start', 'white-space': 'normal',
  'transition-duration': '0s', 'transition-delay': '0s', 'transition-property': 'all', 'animation-name': 'none',
  'animation-duration': '0s', 'animation-delay': '0s', 'font-weight': '400', 'font-style': 'normal',
  'font-family': 'sans-serif', 'letter-spacing': 'normal', 'word-spacing': '0px', 'text-transform': 'none',
  'cursor': 'auto', 'content': 'normal', 'background-image': 'none', 'border-radius': '0px',
  'border-top-style': 'none', 'border-right-style': 'none', 'border-bottom-style': 'none', 'border-left-style': 'none',
  'gap': 'normal', 'row-gap': 'normal', 'column-gap': 'normal', 'scroll-behavior': 'auto', 'will-change': 'auto',
  'margin': '0px', 'padding': '0px', 'border-width': '0px', 'outline-width': '0px', 'text-indent': '0px',
};
/* CSS.supports('display', 'grid') / CSS.supports('(display: grid) and (gap: 1px)'):
   pages ask this to pick fallbacks (some refuse to work when it says no); yes, except for what we surely lack */
const cssMissing = /^(backdrop-filter|-webkit-backdrop-filter|container-type|container|mask|-webkit-mask|mask-image|-webkit-mask-image|scroll-snap-type|view-transition-name|anchor-name|position-anchor)$/i;
function cssSupports(a, b) {
  if (b !== undefined) return !cssMissing.test(str(a).trim()) && str(b).trim() !== '';
  const t = str(a);
  if (/selector\s*\(/i.test(t)) return !/:has\(|:host|::part|::slotted/i.test(t);
  const props = [...t.matchAll(/\(\s*([-\w]+)\s*:/g)].map(m => m[1]);
  return props.length > 0 && props.every(p => !cssMissing.test(p));
}
function computedStyle(el) {
  const id = el && el[ID];
  if (!id) throw new TypeError("getComputedStyle: argument is not an Element");
  const own = el.style;
  return new Proxy(Object.create(CSSStyleDeclaration.prototype), {
    get(t, p) {
      if (typeof p === 'symbol') return undefined;
      if (p === 'getPropertyValue') return name => { const n = str(name); return N.style(id, n) || (own && own.getPropertyValue(n)) || styleDefaults[n] || ''; };
      if (p === 'getPropertyPriority') return () => '';
      if (p === 'item') return () => '';
      if (p === 'length') return 0;
      if (p === 'cssText') return '';
      const k = toKebab(String(p));
      return N.style(id, k) || (own && own.getPropertyValue(k)) || styleDefaults[k] || '';
    },
    set() { return true; },
  });
}

let msgQueue = [];
def(G, {
  window: G, self: G, top: G, parent: G, frames: G, opener: null, frameElement: null, length: 0, closed: false,
  name: '', status: '', origin: location.origin, isSecureContext: location.protocol === 'https:', crossOriginIsolated: false,
  document, location, history, screen: screenObj, localStorage: storage(), sessionStorage: storage(),
  performance: addMissing(G.performance || {now: () => N.now()}, {
    timeOrigin: Date.now() - N.now(), mark() {}, measure() {}, clearMarks() {}, clearMeasures() {},
    getEntries: () => [], getEntriesByType: () => [], getEntriesByName: () => [], setResourceTimingBufferSize() {},
    timing: {navigationStart: Date.now() - N.now(), loadEventEnd: 0, domContentLoadedEventEnd: 0},
    navigation: {type: 0, redirectCount: 0}, memory: {usedJSHeapSize: 0, totalJSHeapSize: 0, jsHeapSizeLimit: 0},
    addEventListener() {}, removeEventListener() {},
  }),
  get innerWidth() { return view()[0]; },
  get innerHeight() { return view()[1]; },
  get outerWidth() { return view()[0]; },
  get outerHeight() { return view()[1]; },
  get devicePixelRatio() { return 1; },
  get scrollX() { return 0; },
  get scrollY() { return view()[2]; },
  get pageXOffset() { return 0; },
  get pageYOffset() { return view()[2]; },
  get screenX() { return 0; }, get screenY() { return 0; }, get screenLeft() { return 0; }, get screenTop() { return 0; },
  get visualViewport() { return {width: view()[0], height: view()[1], scale: 1, offsetLeft: 0, offsetTop: 0, pageLeft: 0, get pageTop() { return view()[2]; }, addEventListener() {}, removeEventListener() {}}; },
  get event() { return currentEvent; },
  set event(v) {},
  scrollTo(x, y) { if (x && typeof x === 'object') y = x.top; if (y !== undefined) N.scrollTo(+y || 0); },
  scroll(x, y) { G.scrollTo(x, y); },
  scrollBy(x, y) { if (x && typeof x === 'object') y = x.top; N.scrollTo(view()[2] + (+y || 0)); },
  getComputedStyle: computedStyle,
  matchMedia(q) {
    q = str(q);
    return Object.assign(new EventTarget(), {media: q, matches: N.media(q), onchange: null, addListener() {}, removeListener() {}});
  },
  getSelection() { return selection; },
  alert(m) { N.log(1, 'alert: ' + str(m)); },
  confirm(m) { N.log(1, 'confirm: ' + str(m)); return false; },
  prompt(m) { N.log(1, 'prompt: ' + str(m)); return null; },
  print() {}, stop() {}, focus() {}, blur() {}, close() {}, moveTo() {}, resizeTo() {}, captureEvents() {}, releaseEvents() {},
  open(url) { if (url) N.log(1, 'window.open blocked: ' + str(url)); return null; },
  postMessage(data, origin) {
    msgQueue.push(data);
    setTimeout(() => { const d = msgQueue.shift(); dispatch(G, new MessageEvent('message', {data: d, origin: location.origin, source: G})); }, 0);
  },
  reportError(e) { report(e); },
  CSS: {supports: cssSupports, escape: cssEscape, px: n => n + 'px', registerProperty() {}, highlights: new Map()},
  Node, Element, HTMLElement, Document, HTMLDocument, Text, Comment, DocumentFragment, CharacterData, ShadowRoot,
  SVGElement, SVGSVGElement, SVGGraphicsElement, HTMLUnknownElement,
  NodeList: Array, HTMLCollection: Array, NamedNodeMap: Array,
  speechSynthesis: undefined, caches: undefined, indexedDB: undefined,
});
Object.setPrototypeOf(G, EventTarget.prototype);   /* window.addEventListener */
for (const e of ['load', 'unload', 'beforeunload', 'resize', 'scroll', 'error', 'message', 'hashchange', 'popstate', 'focus', 'blur', 'online', 'offline', 'pageshow', 'pagehide', 'storage', 'keydown', 'keyup', 'click'])
  if (!('on' + e in G)) G['on' + e] = null;

/* --- What js.c calls --------------------------------------------------------------------------------- */
const MOUSE = new Set(['click', 'dblclick', 'mousedown', 'mouseup', 'mouseover', 'mouseout', 'mouseenter', 'mouseleave', 'mousemove', 'contextmenu', 'auxclick']);
return {
  tick, stopRunning,
  httpDone,
  dispatch(id, type) {
    const t = wrap(id);
    if (!t) return false;
    let ev;
    if (MOUSE.has(type)) ev = new MouseEvent(type, {bubbles: type !== 'mouseenter' && type !== 'mouseleave', cancelable: true, composed: true, detail: 1});
    else if (type === 'submit') ev = new SubmitEvent(type, {bubbles: true, cancelable: true});
    else if (type === 'input') ev = new InputEvent(type, {bubbles: true});
    else if (type === 'change' || type === 'reset' || type === 'toggle') ev = new Event(type, {bubbles: type !== 'toggle'});
    else if (type === 'focus') { focusOn(t); return false; }
    else if (type === 'blur') { if (activeEl === t) focusOn(null); return false; }
    else ev = new Event(type, {bubbles: false, cancelable: false});
    ev.isTrusted = true;
    return !dispatch(t, ev);
  },
  ready() {
    readyState = 'interactive';
    dispatch(document, new Event('readystatechange'));
    dispatch(document, new Event('DOMContentLoaded', {bubbles: true}));
  },
  loaded() {
    readyState = 'complete';
    dispatch(document, new Event('readystatechange'));
    const ev = new Event('load');
    ev.target = document;
    invoke(G, ev, 2);
    dispatch(G, new PageTransitionEvent('pageshow'));
  },
  runUrl,
};
})
