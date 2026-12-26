# Welcome to cody

A fast, native text editor written in **C+** with an SDL3 window.

## Why cody?

- Real piece-table buffer: typing in a 5 MB file never copies the document
- Multi-level undo/redo grouped by typing bursts
- Tabs, workspace file tree, find and replace, command palette
- Syntax highlighting for C/C++, Python, JavaScript/JSON, Markdown, shell

> Open a folder with Cmd+Shift+O, a file with Cmd+O, or the command
> palette with Cmd+Shift+P. Press Cmd+B to toggle this sidebar.

```c
int main(void) {
    cody_insert(doc, 0, "hello", 5);
    return 0;
}
```

Inline `code`, a [link](https://example.com) and a list:

1. Edit
2. Save with Cmd+S
3. Undo with Cmd+Z
