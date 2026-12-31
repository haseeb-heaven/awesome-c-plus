/* csqlite.cp — command line shell for csqlite.
 *
 * Usage: csqlite [OPTIONS] DATABASE [SQL | COMMAND ...]
 * Input can be SQL statements separated by ';' or dot commands (.tables,
 * .schema, .indexes, .dbinfo, .dump, .read, .mode, .headers, .separator,
 * .nullvalue, .help, .quit).  Without -c/-f/SQL arguments, a terminal starts
 * the interactive shell and a pipe runs the script on standard input.
 */
#include "engine.hp"
#include "stdlib/string.hp"

static void cmdlist_release(const char **a) { if (a != (const char **)0) free(a); }

#define CSQL_CLI_VERSION "csqlite 0.1.0"

#define MODE_TABLE 0
#define MODE_LIST 1
#define MODE_CSV 2
#define MODE_JSON 3
#define MODE_LINE 4

class CliOpts {
    int mode;
    int header;
    char separator[16];
    char nullvalue[32];
    int stats;
    int bail;
    int quiet;
    int readonly;

    void init(void);
};

class CliCell {
    int type;
    int is_null;
    int64_t inum;
    double dnum;
    char *text;

    void drop(void);
};

class CliResult {
    int ncols;
    char **names;
    int nrows;
    CliCell **rows;

    void init(void);
    void drop(void);
    void add_row(csqlite_stmt *st);
    void print(const CliOpts *o);
};

void CliOpts::init(void) {
    this->mode = MODE_TABLE;
    this->header = -1;
    snprintf(this->separator, sizeof(this->separator), "|");
    this->nullvalue[0] = 0;
    this->stats = 0;
    this->bail = -1;
    this->quiet = 0;
    this->readonly = 0;
}

void CliCell::drop(void) {
    if (this->text != (char *)0) {
        free(this->text);
        this->text = (char *)0;
    }
}

void CliResult::init(void) {
    this->ncols = 0;
    this->names = (char **)0;
    this->nrows = 0;
    this->rows = (CliCell **)0;
}

void CliResult::drop(void) {
    for (int i = 0; i < this->nrows; i++) {
        if (this->rows[i] != (CliCell *)0) {
            for (int c = 0; c < this->ncols; c++) {
                if (this->rows[i][c].text != (char *)0) free(this->rows[i][c].text);
            }
            free(this->rows[i]);
        }
    }
    free(this->rows);
    this->rows = (CliCell **)0;
    this->nrows = 0;
    this->ncols = 0;
}

void CliResult::add_row(csqlite_stmt *st) {
    if ((this->nrows & (this->nrows - 1)) == 0 && this->nrows > 0) {
        int ncap = this->nrows * 2;
        CliCell **nr = (CliCell **)realloc(this->rows, sizeof(CliCell *) * (size_t)ncap);
        if (nr != (CliCell **)0) this->rows = nr;
        else abort();
    } else if (this->nrows == 0) {
        this->rows = (CliCell **)malloc(sizeof(CliCell *));
        if (this->rows == (CliCell **)0) abort();
    }
    CliCell *cells = (CliCell *)malloc(sizeof(CliCell) * (size_t)this->ncols);
    if (cells == (CliCell *)0) abort();
    for (int c = 0; c < this->ncols; c++) {
        CliCell *cell = &cells[c];
        cell->type = csqlite_column_type(st, c);
        cell->is_null = cell->type == CSQLITE_NULL ? 1 : 0;
        cell->inum = 0;
        cell->dnum = 0.0;
        cell->text = (char *)0;
        if (cell->type == CSQLITE_INTEGER) {
            cell->inum = csqlite_column_int64(st, c);
            char tmp[32];
            snprintf(tmp, sizeof(tmp), "%lld", (long long)cell->inum);
            size_t tn = strlen(tmp) + 1u;
            char *tp = (char *)malloc(tn);
            if (tp == (char *)0) abort();
            memcpy(tp, tmp, tn);
            cell->text = tp;
        } else if (cell->type == CSQLITE_FLOAT) {
            cell->dnum = csqlite_column_double(st, c);
            char tmp[64];
            snprintf(tmp, sizeof(tmp), "%.15g", cell->dnum);
            size_t tn = strlen(tmp) + 1u;
            char *tp = (char *)malloc(tn);
            if (tp == (char *)0) abort();
            memcpy(tp, tmp, tn);
            cell->text = tp;
        } else if (cell->type == CSQLITE_NULL) {
            char *tp = (char *)malloc(1);
            if (tp == (char *)0) abort();
            tp[0] = 0;
            cell->text = tp;
        } else {
            const char *t = csqlite_column_text(st, c);
            int n = csqlite_column_bytes(st, c);
            char *p = (char *)malloc((size_t)n + 1u);
            if (p == (char *)0) abort();
            if (t != (const char *)0 && n > 0) memcpy(p, t, (size_t)n);
            p[n] = 0;
            cell->text = p;
        }
    }
    this->rows[this->nrows] = cells;
    this->nrows++;
}

static void buf_json_escape(Buf *b, const char *s) {
    b->append_ch('"');
    for (int i = 0; s[i] != 0; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"') b->append("\\\"");
        else if (c == '\\') b->append("\\\\");
        else if (c == '\n') b->append("\\n");
        else if (c == '\r') b->append("\\r");
        else if (c == '\t') b->append("\\t");
        else if (c < 0x20) b->printf("\\u%04x", (unsigned int)c);
        else b->append_ch((char)c);
    }
    b->append_ch('"');
}

void CliResult::print(const CliOpts *o) {
    if (this->ncols == 0) return;
    if (o->mode == MODE_TABLE) {
        int width[CSQL_MAX_COLS];
        for (int c = 0; c < this->ncols; c++) {
            int w = this->names[c] != (char *)0 ? (int)strlen(this->names[c]) : 0;
            for (int i = 0; i < this->nrows; i++) {
                CliCell *cell = &this->rows[i][c];
                const char *s = cell->is_null ? o->nullvalue : cell->text;
                int l = (int)strlen(s);
                if (l > w) w = l;
            }
            width[c] = w;
        }
        Buf line = Buf();
        line.append_ch('+');
        for (int c = 0; c < this->ncols; c++) {
            for (int k = 0; k < width[c] + 2; k++) line.append_ch('-');
            line.append_ch('+');
        }
        printf("%s\n", line.cstr());
        line.reset();
        line.append_ch('|');
        for (int c = 0; c < this->ncols; c++) {
            const char *s = this->names[c] != (char *)0 ? this->names[c] : "";
            line.append_ch(' ');
            line.append(s);
            for (int k = (int)strlen(s); k < width[c]; k++) line.append_ch(' ');
            line.append_ch(' ');
            line.append_ch('|');
        }
        printf("%s\n", line.cstr());
        line.reset();
        line.append_ch('+');
        for (int c = 0; c < this->ncols; c++) {
            for (int k = 0; k < width[c] + 2; k++) line.append_ch('-');
            line.append_ch('+');
        }
        printf("%s\n", line.cstr());
        for (int i = 0; i < this->nrows; i++) {
            printf("|");
            for (int c = 0; c < this->ncols; c++) {
                CliCell *cell = &this->rows[i][c];
                const char *s = cell->is_null ? o->nullvalue : cell->text;
                int l = (int)strlen(s);
                printf(" %s", s);
                for (int k = l; k < width[c]; k++) printf(" ");
                printf(" |");
            }
            printf("\n");
        }
        if (this->nrows > 0) printf("%s\n", line.cstr());
        else printf("(0 rows)\n");
        line.drop();
    } else if (o->mode == MODE_LIST) {
        if (o->header) {
            for (int c = 0; c < this->ncols; c++) {
                if (c > 0) printf("%s", o->separator);
                printf("%s", this->names[c] != (char *)0 ? this->names[c] : "");
            }
            printf("\n");
        }
        for (int i = 0; i < this->nrows; i++) {
            for (int c = 0; c < this->ncols; c++) {
                if (c > 0) printf("%s", o->separator);
                CliCell *cell = &this->rows[i][c];
                printf("%s", cell->is_null ? o->nullvalue : cell->text);
            }
            printf("\n");
        }
    } else if (o->mode == MODE_CSV) {
        if (o->header) {
            for (int c = 0; c < this->ncols; c++) {
                if (c > 0) printf(",");
                const char *s = this->names[c] != (char *)0 ? this->names[c] : "";
                int need = strchr(s, ',') != (char *)0 || strchr(s, '"') != (char *)0 || strchr(s, '\n') != (char *)0;
                if (need) {
                    printf("\"");
                    for (int k = 0; s[k] != 0; k++) {
                        if (s[k] == '"') printf("\"\"");
                        else printf("%c", s[k]);
                    }
                    printf("\"");
                } else printf("%s", s);
            }
            printf("\n");
        }
        for (int i = 0; i < this->nrows; i++) {
            for (int c = 0; c < this->ncols; c++) {
                if (c > 0) printf(",");
                CliCell *cell = &this->rows[i][c];
                const char *s = cell->is_null ? o->nullvalue : cell->text;
                int need = strchr(s, ',') != (char *)0 || strchr(s, '"') != (char *)0 || strchr(s, '\n') != (char *)0 ||
                           strchr(s, '\r') != (char *)0;
                if (need) {
                    printf("\"");
                    for (int k = 0; s[k] != 0; k++) {
                        if (s[k] == '"') printf("\"\"");
                        else printf("%c", s[k]);
                    }
                    printf("\"");
                } else printf("%s", s);
            }
            printf("\n");
        }
    } else if (o->mode == MODE_JSON) {
        Buf b = Buf();
        b.append_ch('[');
        for (int i = 0; i < this->nrows; i++) {
            if (i > 0) b.append_ch(',');
            b.append_ch('{');
            for (int c = 0; c < this->ncols; c++) {
                if (c > 0) b.append_ch(',');
                buf_json_escape(&b, this->names[c] != (char *)0 ? this->names[c] : "");
                b.append_ch(':');
                CliCell *cell = &this->rows[i][c];
                if (cell->is_null) b.append("null");
                else if (cell->type == CSQLITE_INTEGER) b.printf("%lld", (long long)cell->inum);
                else if (cell->type == CSQLITE_FLOAT) b.printf("%.15g", cell->dnum);
                else buf_json_escape(&b, cell->text);
            }
            b.append_ch('}');
        }
        b.append("]\n");
        printf("%s", b.cstr());
        b.drop();
    } else {
        for (int i = 0; i < this->nrows; i++) {
            for (int c = 0; c < this->ncols; c++) {
                CliCell *cell = &this->rows[i][c];
                printf("%s = %s\n", this->names[c] != (char *)0 ? this->names[c] : "",
                       cell->is_null ? o->nullvalue : cell->text);
            }
            if (i + 1 < this->nrows) printf("\n");
        }
    }
}

static void cli_stats(double ms, int rows, int changes) {
    fprintf(stderr, "Time: %.3f ms | rows: %d | changes: %d\n", ms, rows, changes);
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

/* Execute exactly one prepared statement and print its result. */
static int cli_exec_statement(csqlite *db, const char *sql, CliOpts *o) {
    csqlite_stmt *st = (csqlite_stmt *)0;
    int rc = csqlite_prepare(db, sql, &st);
    if (rc != CSQLITE_OK) {
        fprintf(stderr, "Error: %s\n", csqlite_errmsg(db));
        return -1;
    }
    CliResult res;
    res.init();
    res.ncols = csqlite_column_count(st);
    res.names = (char **)malloc(sizeof(char *) * (size_t)(res.ncols > 0 ? res.ncols : 1));
    if (res.names == (char **)0) abort();
    for (int c = 0; c < res.ncols; c++) res.names[c] = (char *)csqlite_column_name(st, c);
    double t0 = now_ms();
    int err = 0;
    for (;;) {
        int sr = csqlite_step(st);
        if (sr == CSQLITE_ROW) {
            res.add_row(st);
            continue;
        }
        if (sr == CSQLITE_DONE) break;
        fprintf(stderr, "Error: %s\n", csqlite_errmsg(db));
        err = 1;
        break;
    }
    double ms = now_ms() - t0;
    if (!err && res.ncols > 0) res.print(o);
    if (o->stats) cli_stats(ms, res.nrows, csqlite_changes(db));
    res.drop();
    free(res.names);
    csqlite_finalize(st);
    return err ? -1 : 0;
}

/* ------------------------------------------------------------------ */
/* Dot commands                                                        */
/* ------------------------------------------------------------------ */

static void cli_quote_sql_text(Buf *b, const char *s, int n) {
    b->append_ch('\'');
    for (int i = 0; i < n; i++) {
        if (s[i] == '\'') b->append("''");
        else b->append_ch(s[i]);
    }
    b->append_ch('\'');
}

static void cli_quote_sql_val(Buf *b, const Val *v) {
    if (v->type == VT_NULL) b->append("NULL");
    else if (v->type == VT_INT) b->printf("%lld", (long long)v->i);
    else if (v->type == VT_REAL) b->printf("%.17g", v->r);
    else if (v->type == VT_TEXT) cli_quote_sql_text(b, v->s, v->n);
    else {
        b->append("X'");
        for (int i = 0; i < v->n; i++) b->printf("%02x", (unsigned char)v->s[i]);
        b->append_ch('\'');
    }
}



static void cli_print_schema_table(csqlite *db, TableDef *t) {
    Buf b = Buf();
    b.printf("CREATE TABLE %s (", t->name);
    for (int i = 0; i < t->ncols; i++) {
        ColumnDef *c = &t->cols[i];
        if (i > 0) b.append(", ");
        b.printf("%s", c->name);
        if (c->type[0] != 0) b.printf(" %s", c->type);
        if (c->primary_key) b.append(" PRIMARY KEY");
        if (c->primary_key && c->autoincrement) b.append(" AUTOINCREMENT");
        if (c->not_null && !c->primary_key) b.append(" NOT NULL");
        if (c->unique && !c->primary_key) b.append(" UNIQUE");
        if (c->has_default) {
            b.append(" DEFAULT ");
            cli_quote_sql_val(&b, &c->defval);
        }
    }
    b.append(");");
    printf("%s\n", b.cstr());
    b.drop();
    (void)db;
}

static void cli_print_schema_index(IndexDef *ix) {
    Buf b = Buf();
    b.printf("CREATE %sINDEX %s ON %s (", ix->unique ? "UNIQUE " : "", ix->name, ix->table);
    for (int i = 0; i < ix->ncols; i++) {
        if (i > 0) b.append(", ");
        const char *cn = "?";
        for (int j = 0; j < CSQL_MAX_TABLES; j++) {
            (void)j;
            break;
        }
        b.printf("%d", ix->cols[i]);
        (void)cn;
    }
    b.append(");");
    printf("%s\n", b.cstr());
    b.drop();
}

static int cli_run_text(csqlite *db, CliOpts *o, const char *text, int depth);

static void cli_dot_command(csqlite *db, CliOpts *o, const char *line, int depth) {
    char cmd[64];
    char arg[512];
    cmd[0] = 0;
    arg[0] = 0;
    int i = 0;
    int n = (int)strlen(line);
    while (i < n && isspace((unsigned char)line[i])) i++;
    if (i < n && line[i] == '.') i++;
    int k = 0;
    while (i < n && !isspace((unsigned char)line[i]) && k < 63) cmd[k++] = (char)tolower((unsigned char)line[i++]);
    cmd[k] = 0;
    while (i < n && isspace((unsigned char)line[i])) i++;
    k = 0;
    while (i < n && k < 511) arg[k++] = line[i++];
    while (k > 0 && isspace((unsigned char)arg[k - 1])) k--;
    arg[k] = 0;
    if (cmd[0] == 0) return;
    if (strcmp(cmd, "quit") == 0 || strcmp(cmd, "exit") == 0) {
        exit(0);
    }
    if (strcmp(cmd, "help") == 0) {
        printf("Dot commands:\n");
        printf("  .tables              list tables\n");
        printf("  .schema [TABLE]      show CREATE statements\n");
        printf("  .indexes [TABLE]     list indexes\n");
        printf("  .dbinfo              database statistics\n");
        printf("  .dump                SQL dump of schema and rows\n");
        printf("  .read FILE           run SQL from FILE\n");
        printf("  .mode MODE           table | list | csv | json | line\n");
        printf("  .headers on|off      column headers for list/csv modes\n");
        printf("  .separator STR       list-mode column separator\n");
        printf("  .nullvalue STR       text shown for NULL\n");
        printf("  .help                this list\n");
        printf("  .quit                leave the shell\n");
        return;
    }
    if (strcmp(cmd, "tables") == 0) {
        Buf b = Buf();
        int first = 1;
        for (int t = 0; t < db->ntables; t++) {
            if (!db->tables[t].used) continue;
            if (!first) b.append(" ");
            b.append(db->tables[t].name);
            first = 0;
        }
        b.append("\n");
        printf("%s", b.cstr());
        b.drop();
        return;
    }
    if (strcmp(cmd, "schema") == 0) {
        if (arg[0] == 0) {
            for (int t = 0; t < db->ntables; t++) {
                if (db->tables[t].used) cli_print_schema_table(db, &db->tables[t]);
            }
            for (int x = 0; x < db->nindexes; x++) {
                if (db->indexes[x].used && !db->indexes[x].auto_index) {
                    IndexDef *ix = &db->indexes[x];
                    Buf b = Buf();
                    b.printf("CREATE %sINDEX %s ON %s (", ix->unique ? "UNIQUE " : "", ix->name, ix->table);
                    TableDef *t = db->find_table(ix->table);
                    for (int i = 0; i < ix->ncols; i++) {
                        if (i > 0) b.append(", ");
                        const char *cn = "";
                        if (t != (TableDef *)0) cn = t->column_name(ix->cols[i]);
                        if (cn[0] != 0) b.append(cn);
                        else b.printf("%d", ix->cols[i]);
                    }
                    b.append(");");
                    printf("%s\n", b.cstr());
                    b.drop();
                }
            }
        } else {
            TableDef *t = db->find_table(arg);
            if (t != (TableDef *)0) cli_print_schema_table(db, t);
            for (int x = 0; x < db->nindexes; x++) {
                IndexDef *ix = &db->indexes[x];
                if (!ix->used || ix->auto_index || !str_ieq(ix->table, arg)) continue;
                Buf b = Buf();
                b.printf("CREATE %sINDEX %s ON %s (", ix->unique ? "UNIQUE " : "", ix->name, ix->table);
                for (int i = 0; i < ix->ncols; i++) {
                    if (i > 0) b.append(", ");
                    const char *cn = "";
                    if (t != (TableDef *)0) cn = t->column_name(ix->cols[i]);
                    if (cn[0] != 0) b.append(cn);
                    else b.printf("%d", ix->cols[i]);
                }
                b.append(");");
                printf("%s\n", b.cstr());
                b.drop();
            }
        }
        return;
    }
    if (strcmp(cmd, "indexes") == 0) {
        Buf b = Buf();
        int first = 1;
        for (int x = 0; x < db->nindexes; x++) {
            IndexDef *ix = &db->indexes[x];
            if (!ix->used) continue;
            if (arg[0] != 0 && !str_ieq(ix->table, arg)) continue;
            if (!first) b.append(" ");
            b.append(ix->name);
            first = 0;
        }
        b.append("\n");
        printf("%s", b.cstr());
        b.drop();
        return;
    }
    if (strcmp(cmd, "dbinfo") == 0) {
        int nt = 0;
        int nix = 0;
        for (int t = 0; t < db->ntables; t++) {
            if (db->tables[t].used) nt++;
        }
        for (int x = 0; x < db->nindexes; x++) {
            if (db->indexes[x].used) nix++;
        }
        printf("database: %s\n", db->pager.path);
        printf("page_size: %d\n", CSQL_PAGE_SIZE);
        printf("page_count: %u\n", db->pager.npages);
        printf("file_size: %u\n", db->pager.npages * (uint32_t)CSQL_PAGE_SIZE);
        printf("change_counter: %u\n", db->pager.change_counter);
        printf("tables: %d\n", nt);
        printf("indexes: %d\n", nix);
        printf("journal_mode: delete\n");
        return;
    }
    if (strcmp(cmd, "dump") == 0) {
        for (int t = 0; t < db->ntables; t++) {
            if (!db->tables[t].used) continue;
            TableDef *td = &db->tables[t];
            cli_print_schema_table(db, td);
            BTree tb = db->table_tree(td);
            BCursor c;
            c.t = &tb;
            if (c.first() == 0) {
                Val row[CSQL_MAX_COLS];
                while (c.valid) {
                    int rl = 0;
                    const uint8_t *rec = c.val(&rl);
                    if (record_decode(rec, rl, td->ncols, row) == 0) {
                        Buf b = Buf();
                        b.printf("INSERT INTO %s (", td->name);
                        for (int i = 0; i < td->ncols; i++) {
                            if (i > 0) b.append(", ");
                            b.append(td->cols[i].name);
                        }
                        b.append(") VALUES (");
                        for (int i = 0; i < td->ncols; i++) {
                            if (i > 0) b.append(", ");
                            cli_quote_sql_val(&b, &row[i]);
                        }
                        b.append(");");
                        printf("%s\n", b.cstr());
                        b.drop();
                        for (int i = 0; i < td->ncols; i++) row[i].clear();
                    }
                    c.next();
                }
            }
        }
        for (int x = 0; x < db->nindexes; x++) {
            IndexDef *ix = &db->indexes[x];
            if (!ix->used || ix->auto_index) continue;
            TableDef *t = db->find_table(ix->table);
            Buf b = Buf();
            b.printf("CREATE %sINDEX %s ON %s (", ix->unique ? "UNIQUE " : "", ix->name, ix->table);
            for (int i = 0; i < ix->ncols; i++) {
                if (i > 0) b.append(", ");
                const char *cn = "";
                if (t != (TableDef *)0) cn = t->column_name(ix->cols[i]);
                if (cn[0] != 0) b.append(cn);
                else b.printf("%d", ix->cols[i]);
            }
            b.append(");");
            printf("%s\n", b.cstr());
            b.drop();
        }
        return;
    }
    if (strcmp(cmd, "read") == 0) {
        if (depth > 8) {
            fprintf(stderr, "Error: .read nesting too deep\n");
            return;
        }
        if (arg[0] == 0) {
            fprintf(stderr, "Error: usage: .read FILE\n");
            return;
        }
        FILE *f = fopen(arg, "rb");
        if (f == (FILE *)0) {
            fprintf(stderr, "Error: cannot open %s\n", arg);
            return;
        }
        string content = string("");
        char chunk[4096];
        for (;;) {
            size_t got = fread(chunk, 1, sizeof(chunk), f);
            if (got == 0) break;
            for (size_t i = 0; i < got; i++) content.push_back(chunk[i]);
        }
        fclose(f);
        cli_run_text(db, o, content.c_str(), depth + 1);
        content.drop();
        return;
    }
    if (strcmp(cmd, "mode") == 0) {
        if (str_ieq(arg, "table")) o->mode = MODE_TABLE;
        else if (str_ieq(arg, "list")) o->mode = MODE_LIST;
        else if (str_ieq(arg, "csv")) o->mode = MODE_CSV;
        else if (str_ieq(arg, "json")) o->mode = MODE_JSON;
        else if (str_ieq(arg, "line")) o->mode = MODE_LINE;
        else fprintf(stderr, "Error: unknown mode '%s' (table|list|csv|json|line)\n", arg);
        return;
    }
    if (strcmp(cmd, "headers") == 0) {
        if (str_ieq(arg, "on")) o->header = 1;
        else if (str_ieq(arg, "off")) o->header = 0;
        else fprintf(stderr, "Error: usage: .headers on|off\n");
        return;
    }
    if (strcmp(cmd, "separator") == 0) {
        snprintf(o->separator, sizeof(o->separator), "%s", arg);
        return;
    }
    if (strcmp(cmd, "nullvalue") == 0) {
        snprintf(o->nullvalue, sizeof(o->nullvalue), "%s", arg);
        return;
    }
    fprintf(stderr, "Error: unknown command: .%s (.help for the list)\n", cmd);
}

/* ------------------------------------------------------------------ */
/* Statement splitting                                                 */
/* ------------------------------------------------------------------ */

/* Return the index just past the end of the first statement in s (after its
 * ';'), or n when the statement runs to the end of the text. */
static int cli_statement_end(const char *s, int n, int *complete) {
    int i = 0;
    *complete = 0;
    while (i < n) {
        char c = s[i];
        if (c == '\'') {
            i++;
            while (i < n) {
                if (s[i] == '\'') {
                    if (i + 1 < n && s[i + 1] == '\'') {
                        i += 2;
                        continue;
                    }
                    i++;
                    break;
                }
                i++;
            }
            continue;
        }
        if (c == '"' || c == '`') {
            i++;
            while (i < n && s[i] != c) i++;
            if (i < n) i++;
            continue;
        }
        if (c == '-' && i + 1 < n && s[i + 1] == '-') {
            while (i < n && s[i] != '\n') i++;
            continue;
        }
        if (c == '/' && i + 1 < n && s[i + 1] == '*') {
            i += 2;
            while (i + 1 < n && !(s[i] == '*' && s[i + 1] == '/')) i++;
            if (i + 1 < n) i += 2;
            else i = n;
            continue;
        }
        if (c == ';') {
            *complete = 1;
            return i + 1;
        }
        i++;
    }
    return n;
}

static int cli_run_text(csqlite *db, CliOpts *o, const char *text, int depth) {
    int n = (int)strlen(text);
    int i = 0;
    int had_error = 0;
    while (i < n) {
        int line_start = i == 0 || text[i - 1] == '\n';
        while (i < n && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n')) i++;
        if (i >= n) break;
        if (text[i] == '.' && line_start) {
            int j = i;
            while (j < n && text[j] != '\n') j++;
            char line[1024];
            int len = j - i < 1023 ? j - i : 1023;
            memcpy(line, text + i, (size_t)len);
            line[len] = 0;
            cli_dot_command(db, o, line, depth);
            i = j;
            continue;
        }
        if (text[i] == ';') {
            i++;
            continue;
        }
        int complete = 0;
        int end = cli_statement_end(text + i, n - i, &complete);
        char *stmt = (char *)malloc((size_t)end + 1u);
        if (stmt == (char *)0) abort();
        memcpy(stmt, text + i, (size_t)end);
        stmt[end] = 0;
        i += end;
        if (!sql_is_blank(stmt)) {
            if (cli_exec_statement(db, stmt, o) != 0) {
                had_error = 1;
                if (o->bail) {
                    free(stmt);
                    break;
                }
            }
        }
        free(stmt);
        if (!complete) break;
    }
    return had_error ? -1 : 0;
}

/* ------------------------------------------------------------------ */
/* Self test                                                           */
/* ------------------------------------------------------------------ */

static int g_selftest_pass = 0;
static int g_selftest_fail = 0;

static void st_check(const char *name, int cond) {
    if (cond) {
        g_selftest_pass++;
        printf("[ ok ] %s\n", name);
    } else {
        g_selftest_fail++;
        printf("[FAIL] %s\n", name);
    }
}

static int st_exec(csqlite *db, const char *sql) {
    CPLUS_NULLABLE char *err = 0;
    int rc = csqlite_exec(db, sql, &err);
    if (err != (char *)0) free(err);
    return rc == CSQLITE_OK ? 1 : 0;
}

static int st_count(csqlite *db, const char *sql, int64_t *out) {
    csqlite_stmt *st = (csqlite_stmt *)0;
    if (csqlite_prepare(db, sql, &st) != CSQLITE_OK) return 0;
    int rc = csqlite_step(st);
    int ok = rc == CSQLITE_ROW;
    if (ok) *out = csqlite_column_int64(st, 0);
    csqlite_finalize(st);
    return ok;
}

static int st_text_eq(csqlite *db, const char *sql, const char *want) {
    csqlite_stmt *st = (csqlite_stmt *)0;
    if (csqlite_prepare(db, sql, &st) != CSQLITE_OK) return 0;
    int rc = csqlite_step(st);
    int ok = 0;
    if (rc == CSQLITE_ROW) {
        const char *t = csqlite_column_text(st, 0);
        ok = t != (const char *)0 && strcmp(t, want) == 0;
    }
    csqlite_finalize(st);
    return ok;
}

static int st_fails(csqlite *db, const char *sql) {
    CPLUS_NULLABLE char *err = 0;
    int rc = csqlite_exec(db, sql, &err);
    if (err != (char *)0) free(err);
    return rc != CSQLITE_OK;
}

static int run_selftest(void) {
    char path[256];
    snprintf(path, sizeof(path), "/tmp/csqlite-selftest-%d.db", (int)getpid());
    unlink(path);
    char jpath[300];
    snprintf(jpath, sizeof(jpath), "%s-journal", path);
    unlink(jpath);
    csqlite *db = (csqlite *)0;
    if (csqlite_open(path, &db) != CSQLITE_OK) {
        printf("selftest: cannot open temporary database\n");
        return 1;
    }
    int64_t n = 0;
    st_check("create table", st_exec(db, "CREATE TABLE t (id INTEGER PRIMARY KEY, name TEXT NOT NULL, score REAL, team TEXT)"));
    st_check("insert rows", st_exec(db, "INSERT INTO t (name, score, team) VALUES ('ann', 1.5, 'red'), ('bob', 2.5, 'blue'), ('cid', 3.0, 'red')") && csqlite_changes(db) == 3);
    st_check("rowid last insert", csqlite_last_insert_rowid(db) == 3);
    st_check("select count", st_count(db, "SELECT count(*) FROM t", &n) && n == 3);
    st_check("where + order", st_text_eq(db, "SELECT name FROM t WHERE score > 1.6 ORDER BY score DESC LIMIT 1", "cid"));
    st_check("group by + having", st_text_eq(db, "SELECT team FROM t GROUP BY team HAVING count(*) = 2", "red"));
    st_check("update", st_exec(db, "UPDATE t SET score = score + 1 WHERE name = 'ann'") && st_count(db, "SELECT count(*) FROM t WHERE score = 2.5", &n) && n == 2);
    st_check("delete", st_exec(db, "DELETE FROM t WHERE name = 'bob'") && st_count(db, "SELECT count(*) FROM t", &n) && n == 2);
    st_check("index", st_exec(db, "CREATE INDEX idx_score ON t(score)") && st_count(db, "SELECT count(*) FROM t WHERE score = 2.5", &n) && n == 1);
    st_check("join", st_exec(db, "CREATE TABLE u (id INTEGER PRIMARY KEY, label TEXT); INSERT INTO u (label) VALUES ('red'), ('blue')") &&
                       st_count(db, "SELECT count(*) FROM t JOIN u ON u.label = t.team WHERE u.id = 1 AND t.name = 'ann'", &n) && n == 1);
    st_check("transaction rollback", st_exec(db, "BEGIN") && st_exec(db, "DELETE FROM t") &&
                                    st_exec(db, "ROLLBACK") && st_count(db, "SELECT count(*) FROM t", &n) && n == 2);
    st_check("transaction commit", st_exec(db, "BEGIN") && st_exec(db, "INSERT INTO t (name, score, team) VALUES ('dee', 4.0, 'blue')") &&
                                   st_exec(db, "COMMIT") && st_count(db, "SELECT count(*) FROM t", &n) && n == 3);
    st_check("not null rejected", st_fails(db, "INSERT INTO t (name, score, team) VALUES (NULL, 1.0, 'x')"));
    st_check("duplicate primary key rejected", st_fails(db, "INSERT INTO t (id, name, score, team) VALUES (1, 'dup', 0.0, 'x')"));
    st_check("unknown table rejected", st_fails(db, "SELECT * FROM missing_table"));
    st_check("syntax error rejected", st_fails(db, "SELEC 1 FROM"));
    st_check("distinct", st_count(db, "SELECT count(DISTINCT team) FROM t", &n) && n == 2);
    csqlite_close(db);
    unlink(path);
    unlink(jpath);
    printf("selftest: %d passed, %d failed\n", g_selftest_pass, g_selftest_fail);
    return g_selftest_fail == 0 ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* Help and main                                                       */
/* ------------------------------------------------------------------ */

static void print_help(void) {
    printf("csqlite — embedded relational SQL database\n\n");
    printf("Usage: csqlite [OPTIONS] DATABASE [SQL | COMMAND ...]\n\n");
    printf("Options:\n");
    printf("  -h, --help              show this help\n");
    printf("  -V, --version           show version\n");
    printf("      --selftest          run the built-in self test suite\n");
    printf("  -c, --command SQL       execute SQL and exit (repeatable)\n");
    printf("  -f, --file FILE         execute SQL from FILE (repeatable)\n");
    printf("      --readonly          open the database read-only\n");
    printf("      --mode MODE         output mode: table (default), list, csv, json, line\n");
    printf("      --table|--list|--csv|--json|--line   shorthand for --mode\n");
    printf("      --header            print column headers (list/csv)\n");
    printf("      --no-header         suppress column headers\n");
    printf("      --separator STR     list-mode column separator (default '|')\n");
    printf("      --nullvalue STR     text shown for NULL (default empty)\n");
    printf("      --stats             print timing/row/change counts to stderr\n");
    printf("      --bail              stop after the first error\n");
    printf("      --no-bail           keep going after errors\n");
    printf("  -q, --quiet             suppress the interactive banner\n\n");
    printf("Interactive commands: .tables .schema [T] .indexes [T] .dbinfo .dump\n");
    printf("                     .read FILE .mode MODE .headers on|off .quit .help\n");
    printf("SQL: CREATE TABLE / DROP TABLE / CREATE [UNIQUE] INDEX / DROP INDEX /\n");
    printf("     INSERT / SELECT (WHERE, JOIN, GROUP BY, HAVING, ORDER BY, LIMIT) /\n");
    printf("     UPDATE / DELETE / BEGIN / COMMIT / ROLLBACK / EXPLAIN QUERY PLAN.\n");
}

static int cli_read_file(const char *path, string *out) {
    FILE *f = fopen(path, "rb");
    if (f == (FILE *)0) return 0;
    char chunk[4096];
    for (;;) {
        size_t got = fread(chunk, 1, sizeof(chunk), f);
        if (got == 0) break;
        for (size_t i = 0; i < got; i++) out->push_back(chunk[i]);
    }
    fclose(f);
    return 1;
}

static int is_complete_sql(const char *s) {
    int n = (int)strlen(s);
    int complete = 0;
    int e = cli_statement_end(s, n, &complete);
    return complete || (e < n);
}

int main(int argc, char **argv) {
    CliOpts opts;
    opts.init();
    int selftest = 0;
    CPLUS_NULLABLE const char *dbpath = 0;
    int ncmds = 0;
    int cap = 4;
    const char **cmd_kind = (const char **)malloc(sizeof(char *) * (size_t)cap);
    const char **cmd_text = (const char **)malloc(sizeof(char *) * (size_t)cap);
    if (cmd_kind == (const char **)0 || cmd_text == (const char **)0) abort();
    int bad_opt = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            print_help();
            return 0;
        }
        if (strcmp(a, "-V") == 0 || strcmp(a, "--version") == 0) {
            printf("%s\n", CSQL_CLI_VERSION);
            return 0;
        }
        if (strcmp(a, "--selftest") == 0) {
            selftest = 1;
            continue;
        }
        if (strcmp(a, "-q") == 0 || strcmp(a, "--quiet") == 0) {
            opts.quiet = 1;
            continue;
        }
        if (strcmp(a, "--stats") == 0) {
            opts.stats = 1;
            continue;
        }
        if (strcmp(a, "--readonly") == 0) {
            opts.readonly = 1;
            continue;
        }
        if (strcmp(a, "--bail") == 0) {
            opts.bail = 1;
            continue;
        }
        if (strcmp(a, "--no-bail") == 0) {
            opts.bail = 0;
            continue;
        }
        if (strcmp(a, "--header") == 0) {
            opts.header = 1;
            continue;
        }
        if (strcmp(a, "--no-header") == 0) {
            opts.header = 0;
            continue;
        }
        if (strcmp(a, "--table") == 0) {
            opts.mode = MODE_TABLE;
            continue;
        }
        if (strcmp(a, "--list") == 0) {
            opts.mode = MODE_LIST;
            continue;
        }
        if (strcmp(a, "--csv") == 0) {
            opts.mode = MODE_CSV;
            continue;
        }
        if (strcmp(a, "--json") == 0) {
            opts.mode = MODE_JSON;
            continue;
        }
        if (strcmp(a, "--line") == 0) {
            opts.mode = MODE_LINE;
            continue;
        }
        if (strcmp(a, "--mode") == 0 && i + 1 < argc) {
            const char *m = argv[++i];
            if (str_ieq(m, "table")) opts.mode = MODE_TABLE;
            else if (str_ieq(m, "list")) opts.mode = MODE_LIST;
            else if (str_ieq(m, "csv")) opts.mode = MODE_CSV;
            else if (str_ieq(m, "json")) opts.mode = MODE_JSON;
            else if (str_ieq(m, "line")) opts.mode = MODE_LINE;
            else {
                fprintf(stderr, "csqlite: unknown mode: %s\n", m);
                bad_opt = 1;
            }
            continue;
        }
        if (strcmp(a, "--separator") == 0 && i + 1 < argc) {
            snprintf(opts.separator, sizeof(opts.separator), "%s", argv[++i]);
            continue;
        }
        if (strcmp(a, "--nullvalue") == 0 && i + 1 < argc) {
            snprintf(opts.nullvalue, sizeof(opts.nullvalue), "%s", argv[++i]);
            continue;
        }
        if ((strcmp(a, "-c") == 0 || strcmp(a, "--command") == 0) && i + 1 < argc) {
            if (ncmds == cap) {
                int ncap = cap * 2;
                const char **nk = (const char **)malloc(sizeof(char *) * (size_t)ncap);
                const char **nt = (const char **)malloc(sizeof(char *) * (size_t)ncap);
                if (nk == (const char **)0 || nt == (const char **)0) abort();
                memcpy(nk, cmd_kind, sizeof(char *) * (size_t)ncmds);
                memcpy(nt, cmd_text, sizeof(char *) * (size_t)ncmds);
                cmdlist_release(cmd_kind);
                cmdlist_release(cmd_text);
                cmd_kind = (const char **)0;
                cmd_text = (const char **)0;
                cmd_kind = nk;
                cmd_text = nt;
                cap = ncap;
            }
            cmd_kind[ncmds] = "sql";
            cmd_text[ncmds] = argv[++i];
            ncmds++;
            continue;
        }
        if ((strcmp(a, "-f") == 0 || strcmp(a, "--file") == 0) && i + 1 < argc) {
            if (ncmds == cap) {
                int ncap = cap * 2;
                const char **nk = (const char **)malloc(sizeof(char *) * (size_t)ncap);
                const char **nt = (const char **)malloc(sizeof(char *) * (size_t)ncap);
                if (nk == (const char **)0 || nt == (const char **)0) abort();
                memcpy(nk, cmd_kind, sizeof(char *) * (size_t)ncmds);
                memcpy(nt, cmd_text, sizeof(char *) * (size_t)ncmds);
                cmdlist_release(cmd_kind);
                cmdlist_release(cmd_text);
                cmd_kind = (const char **)0;
                cmd_text = (const char **)0;
                cmd_kind = nk;
                cmd_text = nt;
                cap = ncap;
            }
            cmd_kind[ncmds] = "file";
            cmd_text[ncmds] = argv[++i];
            ncmds++;
            continue;
        }
        if (a[0] == '-' && a[1] != 0) {
            fprintf(stderr, "csqlite: unknown option: %s\n", a);
            bad_opt = 1;
            continue;
        }
        if (dbpath == (const char *)0) {
            dbpath = a;
        } else {
            if (ncmds == cap) {
                int ncap = cap * 2;
                const char **nk = (const char **)malloc(sizeof(char *) * (size_t)ncap);
                const char **nt = (const char **)malloc(sizeof(char *) * (size_t)ncap);
                if (nk == (const char **)0 || nt == (const char **)0) abort();
                memcpy(nk, cmd_kind, sizeof(char *) * (size_t)ncmds);
                memcpy(nt, cmd_text, sizeof(char *) * (size_t)ncmds);
                cmdlist_release(cmd_kind);
                cmdlist_release(cmd_text);
                cmd_kind = (const char **)0;
                cmd_text = (const char **)0;
                cmd_kind = nk;
                cmd_text = nt;
                cap = ncap;
            }
            cmd_kind[ncmds] = "sql";
            cmd_text[ncmds] = a;
            ncmds++;
        }
    }
    if (bad_opt) {
        cmdlist_release(cmd_kind);
        cmdlist_release(cmd_text);
        return 2;
    }
    if (selftest) {
        cmdlist_release(cmd_kind);
        cmdlist_release(cmd_text);
        return run_selftest();
    }
    if (dbpath == (const char *)0) {
        fprintf(stderr, "csqlite: no database file given (use --help)\n");
        cmdlist_release(cmd_kind);
        cmdlist_release(cmd_text);
        return 2;
    }
    int flags = CSQLITE_OPEN_READWRITE | CSQLITE_OPEN_CREATE;
    if (opts.readonly) flags = CSQLITE_OPEN_READONLY;
    csqlite *db = (csqlite *)0;
    if (csqlite_open_v2(dbpath, &db, flags) != CSQLITE_OK) {
        fprintf(stderr, "csqlite: %s\n", csqlite_last_open_error());
        cmdlist_release(cmd_kind);
        cmdlist_release(cmd_text);
        return 1;
    }
    int header_was_default = opts.header < 0;
    if (header_was_default) opts.header = opts.mode == MODE_CSV ? 1 : 0;
    int had_error = 0;
    if (ncmds > 0) {
        if (opts.bail < 0) opts.bail = 1;
        for (int i = 0; i < ncmds && !had_error; i++) {
            if (strcmp(cmd_kind[i], "file") == 0) {
                string text = string("");
                if (!cli_read_file(cmd_text[i], &text)) {
                    fprintf(stderr, "csqlite: cannot open %s\n", cmd_text[i]);
                    had_error = 1;
                    text.drop();
                    break;
                }
                if (cli_run_text(db, &opts, text.c_str(), 0) != 0) had_error = 1;
                text.drop();
            } else {
                if (cli_run_text(db, &opts, cmd_text[i], 0) != 0) had_error = 1;
            }
        }
    } else if (!isatty(fileno(stdin))) {
        if (opts.bail < 0) opts.bail = 1;
        Buf all = Buf();
        char chunk[4096];
        for (;;) {
            size_t got = fread(chunk, 1, sizeof(chunk), stdin);
            if (got == 0) break;
            all.append_n(chunk, got);
        }
        if (cli_run_text(db, &opts, all.cstr(), 0) != 0) had_error = 1;
        all.drop();
    } else {
        if (opts.bail < 0) opts.bail = 0;
        if (!opts.quiet) {
            printf("%s — embedded SQL database (type .help for commands)\n", CSQL_CLI_VERSION);
        }
        Buf pending = Buf();
        char line[4096];
        for (;;) {
            if (pending.size() == 0) printf("csqlite> ");
            else printf("   ...> ");
            fflush(stdout);
            if (fgets(line, sizeof(line), stdin) == (char *)0) {
                printf("\n");
                break;
            }
            if (pending.size() == 0) {
                const char *p = line;
                while (*p == ' ' || *p == '\t') p++;
                if (*p == '.') {
                    cli_dot_command(db, &opts, p, 0);
                    continue;
                }
                if (*p == 0 || *p == '\n' || *p == '\r') continue;
            }
            pending.append(line);
            if (is_complete_sql(pending.cstr()) || sql_is_blank(pending.cstr())) {
                cli_run_text(db, &opts, pending.cstr(), 0);
                pending.reset();
            }
        }
        pending.drop();
    }
    csqlite_close(db);
    cmdlist_release(cmd_kind);
    cmdlist_release(cmd_text);
    return had_error ? 1 : 0;
}
