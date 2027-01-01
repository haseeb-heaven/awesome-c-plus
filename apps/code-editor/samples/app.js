// tiny event bus used by the demo page
const listeners = new Map();

export function on(name, fn) {
  const list = listeners.get(name) || [];
  list.push(fn);
  listeners.set(name, list);
  return () => off(name, fn);
}

export function emit(name, payload) {
  for (const fn of listeners.get(name) || []) fn(payload);
}

const banner = `code editor ${1 + 1}`;
console.log(banner);
