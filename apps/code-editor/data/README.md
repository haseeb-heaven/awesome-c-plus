# code-editor data

`language-specs/` and `styles/` are loaded by GtkSourceView 5 at startup
(`gtk_source_language_manager_append_search_path` /
`gtk_source_style_scheme_manager_append_search_path`).

| File | Origin | License |
| --- | --- | --- |
| `language-specs/cplus.lang` | Written for this project (keywords follow the C+ compiler's `CPlusLexer.cpp` / `LangFeatures.h`), taken from the C+ GTK4 PoC at `haseeb-heaven/c-plus/examples/gtk4_editor/lang-specs/cplus.lang` | MIT (same as this repository) |
| `language-specs/c.lang`, `python.lang`, `javascript.lang` (id `js`), `json.lang`, `markdown.lang`, `sh.lang` | Copied unmodified from GtkSourceView 5 (`libgedit-gtksourceview` 299.8.0, Homebrew) | LGPL-2.1-or-later |
| `styles/classic.xml`, `styles/oblivion.xml` | Copied from GtkSourceView 5 with the `version="1.0"` attribute and `name` attribute GtkSourceView 5.22 requires | LGPL-2.1-or-later |

`classic` is the light theme scheme and `oblivion` the dark one. The
GtkSourceView language files carry their original copyright headers; they are
distributed under the GNU LGPL 2.1 or later, like GtkSourceView itself.
