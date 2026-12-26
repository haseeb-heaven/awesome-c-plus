# The C+ Writer Field Guide

A practical handbook for writing, structuring and publishing documents with **cwriter**, the rich-text editor written in Modern C+.

<center>A desktop document editor with a real layout engine: pagination, rich text, tables and images.</center>

## Why a document editor in C+?

Most desktop editors hide their layout engine behind layers of frameworks. cwriter keeps the whole pipeline visible: a plain document model, a deterministic paginator built on **stb_truetype** metrics, and an SDL3 renderer that draws exactly what gets exported. Every stage is covered by unit, integration and end-to-end tests.

The editor is comfortable for real work:

- Write with **bold**, *italic* and <u>underlined</u> runs across paragraphs.
- Structure long documents with headings, bullet lists and numbered lists.
- Lay out data in tables, and drop figures in from image files.
- Search and replace with the built-in find bar, undo and redo without limits.
- Preview every page together in print preview before exporting.

## Getting started

Create a document from the editor window or convert an existing Markdown file on the command line. The native `.cwd` format stores the full document as JSON, so it diffs cleanly in version control.

1. Open the editor: `cwriter samples/welcome.md`.
2. Click a paragraph and start typing; use the toolbar or Cmd+B / Cmd+I / Cmd+U for inline styling.
3. Press Cmd+S to save the editable `.cwd` copy, then export with the MD, HTML or RTF toolbar buttons.
4. Run `cwriter --render samples/welcome.md --png page1.png` to produce a page image headlessly.

## The pipeline at a glance

![cwriter format pipeline](diagram.png =520)

<center>Figure 1 — source formats are parsed into one document model and rendered or exported from there.</center>

## Format support

cwriter imports Markdown and HTML and exports Markdown, HTML, RTF and its own `.cwd` format. The table below records exactly what the importer and exporters understand today.

| Feature | CWD | Markdown | HTML | RTF |
| --- | --- | --- | --- | --- |
| Headings (1-4) | yes | yes | yes | yes |
| Bold / italic | yes | yes | yes | yes |
| Underline | yes | inline HTML | yes | yes |
| Bullet + numbered lists | yes | yes | yes | yes |
| Tables | yes | yes | yes | yes |
| Images | yes | yes | yes | placeholder |
| Alignment | yes | HTML block | yes | yes |
| Page pagination | yes | computed | CSS flow | word-wrap |

## Working with tables

Tables are edited cell by cell: click into any cell, type, and use the arrow keys to move between cells. Each cell holds its own styled text, and the layout engine wraps every cell independently before sizing the row to the tallest column.

| Stage | Input | Output | Tested by |
| --- | --- | --- | --- |
| Parse | `.md`, `.html`, `.cwd` | document model | 70 self-test checks |
| Edit | keystrokes, toolbar | model changes + undo | end-to-end GUI test |
| Layout | document model | pages, lines, spans | 120-paragraph pagination test |
| Render | layout | PNG page image | golden pixel checks |

## Exporting your work

Every export is produced by the same functions the test-suite asserts against. A Markdown export round-trips back into an identical document; HTML export embeds a compact style sheet so the output stands alone; RTF export carries character formatting, lists, tables and alignment into any word processor.

For printing, toggle **Preview** (Cmd+P) to see all pages — the layout places successive pages two to a row at half scale, exactly as they will paginate.

<center>End of the field guide — happy writing with cwriter.</center>
