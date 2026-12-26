// app.js — tiny todo store used by the smoo demo
const STORAGE_KEY = "smoo.todos";

export class TodoStore {
  constructor() {
    this.todos = JSON.parse(localStorage.getItem(STORAGE_KEY) || "[]");
  }

  add(title) {
    const item = { id: Date.now(), title, done: false };
    this.todos.push(item);
    this.save();
    return item;
  }

  toggle(id) {
    const t = this.todos.find((x) => x.id === id);
    if (t) t.done = !t.done;
    this.save();
  }

  save() {
    localStorage.setItem(STORAGE_KEY, JSON.stringify(this.todos));
  }
}

const store = new TodoStore();
const msg = `Loaded ${store.todos.length} todos`;
console.log(msg);
