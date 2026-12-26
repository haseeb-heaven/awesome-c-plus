/* celf — ELF64 reader, writer and inspection utilities written in Modern C+.
 *
 * Read side: header, sections, segments, symbols (.symtab/.dynsym), relocations
 * (RELA/REL), dynamic section, notes, strings, hex dumps, lookup and a
 * structural validator.  Write side: minimal Linux ELF64 executables and
 * relocatable objects for x86-64 and AArch64, plus byte / entry-point patches.
 */
#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "elf_format.hp"
#include "elf_image.hp"
#include "elf_writer.hp"

#define CELF_VERSION "1.0.0"
#define CELF_PROGRAM "celf"

static void print_usage(FILE *out) {
    fprintf(out,
            "celf %s — ELF64 reader, writer and inspection utilities\n"
            "\n"
            "usage: celf <command> [options] <file>\n"
            "\n"
            "inspect:\n"
            "  header FILE                       print the ELF header\n"
            "  info FILE                         one-screen summary of the file\n"
            "  sections FILE                     print the section header table\n"
            "  segments FILE                     print the program header table\n"
            "  symbols FILE [--dyn|--symtab]     print symbol tables\n"
            "  relocs FILE [--dyn]               print relocation tables\n"
            "  dynamic FILE                      print the dynamic section\n"
            "  notes FILE                        print note sections (build-id, ABI tag)\n"
            "  strings FILE [--section S] [--min N]   printable strings with file offsets\n"
            "  dump FILE --section S [--offset N] [--length N] [--raw]   hex dump a section\n"
            "  lookup FILE SYMBOL                resolve a symbol by name\n"
            "  check FILE                        validate ELF64 structure (exit 1 on errors)\n"
            "\n"
            "write / patch:\n"
            "  write exec --arch x86_64|aarch64 -o OUT [--message TEXT]   static Linux executable\n"
            "  write obj  --arch x86_64|aarch64 -o OUT                    relocatable object\n"
            "  patch FILE (--section S --offset N --hex BYTES | --entry ADDR)\n"
            "             (-o OUT | --in-place)                           patch bytes or e_entry\n"
            "\n"
            "other:\n"
            "  --selftest                        run the built-in self tests\n"
            "  --version                         print the version\n"
            "  --help                            show this help\n"
            "\n"
            "exit status: 0 ok, 1 inspection or validation failure, 2 usage error\n",
            CELF_VERSION);
}

static const char *argv_str(char **argv, int i) {
    const char *p = argv[i];
    if (p == (const char *)0)
        return "";
    return p;
}

static int parse_u64(const char *s, uint64_t *out) {
    char * CPLUS_NULLABLE end = (char *)0;
    unsigned long long v;
    if (s == (const char *)0 || s[0] == '\0')
        return -1;
    errno = 0;
    v = strtoull(s, &end, 0);
    if (errno != 0 || end == s || *end != '\0')
        return -1;
    *out = (uint64_t)v;
    return 0;
}

static int hex_nibble(int c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

/* Parse "90 90 0f05" or "0x90,0x90" into bytes. */
static int parse_hex_bytes(const char *s, unsigned char *out, size_t cap, size_t *out_n) {
    size_t n = 0;
    size_t i = 0;
    while (s[i] != '\0') {
        int hi;
        int lo;
        while (s[i] == ' ' || s[i] == '\t' || s[i] == ',' || s[i] == '\n')
            i++;
        if (s[i] == '\0')
            break;
        if (s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X'))
            i += 2;
        hi = hex_nibble((unsigned char)s[i]);
        if (hi < 0)
            return -1;
        i++;
        lo = hex_nibble((unsigned char)s[i]);
        if (lo < 0)
            return -1;
        i++;
        if (n >= cap)
            return -1;
        out[n++] = (unsigned char)((hi << 4) | lo);
        while (s[i] == ' ' || s[i] == '\t' || s[i] == ',')
            i++;
    }
    if (n == 0)
        return -1;
    *out_n = n;
    return 0;
}

static int open_image(const char *path, ElfImage *img) {
    if (img->load(path) != 0) {
        fprintf(stderr, "%s: %s\n", CELF_PROGRAM, img->last_error());
        return -1;
    }
    if (img->parse() != 0) {
        fprintf(stderr, "%s: %s: %s\n", CELF_PROGRAM, path, img->last_error());
        return -1;
    }
    return 0;
}

static int image_has_interp(ElfImage *img) {
    size_t i;
    for (i = 0; i < img->seg_count; i++) {
        if (img->segs[i].type == PT_INTERP)
            return 1;
    }
    return 0;
}

static const char *image_type_text(ElfImage *img) {
    const char * CPLUS_NULLABLE name;
    if (img->e_type == ET_DYN && image_has_interp(img))
        return "DYN (Position-Independent Executable file)";
    name = elf_type_name(img->e_type);
    if (name == (const char *)0)
        return "UNKNOWN";
    return name;
}

static void format_unknown(char *buf, size_t bufsz, const char *prefix, uint32_t v) {
    snprintf(buf, bufsz, "%s (0x%x)", prefix, v);
}

static const char *section_kind_text(uint32_t type, char *buf, size_t bufsz) {
    const char * CPLUS_NULLABLE name = elf_section_type_name(type);
    if (name == (const char *)0) {
        snprintf(buf, bufsz, "UNKNOWN_0x%x", type);
        return buf;
    }
    return name;
}

static const char *segment_kind_text(uint32_t type, char *buf, size_t bufsz) {
    const char * CPLUS_NULLABLE name = elf_segment_type_name(type);
    if (name == (const char *)0) {
        snprintf(buf, bufsz, "UNKNOWN_0x%x", type);
        return buf;
    }
    return name;
}

/* ---- header ------------------------------------------------------------ */

static int cmd_header(const char *path) {
    ElfImage img = ElfImage();
    unsigned char *id;
    int i;
    char kbuf[64];
    const char *kind;
    if (open_image(path, &img) != 0) {
        return 1;
    }
    id = img.ident;
    printf("ELF Header:\n");
    printf("  Magic:   ");
    for (i = 0; i < 16; i++)
        printf("%s%02x", i == 0 ? "" : " ", (unsigned)id[i]);
    printf("\n");
    printf("  Class:                             %s\n", id[EI_CLASS] == ELFCLASS64 ? "ELF64" : "UNKNOWN");
    printf("  Data:                              %s\n",
           img.big ? "2's complement, big endian" : "2's complement, little endian");
    printf("  Version:                           %u%s\n", (unsigned)id[EI_VERSION],
           id[EI_VERSION] == EV_CURRENT ? " (current)" : "");
    if (elf_osabi_name(id[EI_OSABI]) != (const char *)0)
        printf("  OS/ABI:                            %s\n", elf_osabi_name(id[EI_OSABI]));
    else
        printf("  OS/ABI:                            UNIX - <unknown: %u>\n", (unsigned)id[EI_OSABI]);
    printf("  ABI Version:                       %u\n", (unsigned)id[EI_ABIVERSION]);
    printf("  Type:                              %s\n", image_type_text(&img));
    if (elf_machine_name(img.e_machine) != (const char *)0)
        printf("  Machine:                           %s\n", elf_machine_name(img.e_machine));
    else {
        format_unknown(kbuf, sizeof(kbuf), "UNKNOWN", img.e_machine);
        printf("  Machine:                           %s\n", kbuf);
    }
    printf("  Version:                           0x%x\n", (unsigned)img.e_version);
    printf("  Entry point address:               0x%llx\n", (unsigned long long)img.e_entry);
    printf("  Start of program headers:          %llu (bytes into file)\n", (unsigned long long)img.e_phoff);
    printf("  Start of section headers:          %llu (bytes into file)\n", (unsigned long long)img.e_shoff);
    printf("  Flags:                             0x%x\n", (unsigned)img.e_flags);
    printf("  Size of this header:               %u (bytes)\n", (unsigned)img.e_ehsize);
    printf("  Size of program headers:           %u (bytes)\n", (unsigned)img.e_phentsize);
    printf("  Number of program headers:         %u\n", (unsigned)img.raw_phnum);
    printf("  Size of section headers:           %u (bytes)\n", (unsigned)img.e_shentsize);
    printf("  Number of section headers:         %u\n", (unsigned)img.raw_shnum);
    printf("  Section header string table index: %u\n", (unsigned)img.raw_shstrndx);
    (void)kind;
    return 0;
}

/* ---- sections ---------------------------------------------------------- */

static int cmd_sections(const char *path) {
    ElfImage img = ElfImage();
    size_t i;
    if (open_image(path, &img) != 0) {
        return 1;
    }
    if (img.sec_count == 0) {
        printf("There are no sections in this file.\n");
        return 0;
    }
    printf("There are %zu section headers, starting at offset 0x%llx:\n\n", img.sec_count,
           (unsigned long long)img.e_shoff);
    printf("Section Headers:\n");
    printf("  [Nr] %-17s %-16s %-16s %-6s %-6s %-4s %-3s %-4s %-2s %-3s %-2s\n", "Name", "Type", "Address", "Off",
           "Size", "ES", "Flg", "Lk", "Inf", "Al", "Ent");
    for (i = 0; i < img.sec_count; i++) {
        ElfSection *s = &img.secs[i];
        char kbuf[40];
        char fbuf[16];
        elf_section_flags_str(s->flags, fbuf, sizeof(fbuf));
        printf("  [%2zu] %-17s %-16s %016llx %06llx %06llx %02llx %-3s %-4u %-2u %-3llu %-2llu\n", i, s->name,
               section_kind_text(s->type, kbuf, sizeof(kbuf)), (unsigned long long)s->addr,
               (unsigned long long)s->offset, (unsigned long long)s->size, (unsigned long long)s->entsize, fbuf,
               (unsigned)s->link, (unsigned)s->info, (unsigned long long)s->addralign,
               (unsigned long long)s->entsize);
    }
    printf("Key to Flags:\n  W (write), A (alloc), X (execute), M (merge), S (strings), I (info),\n"
           "  L (link order), O (extra OS processing required), G (group), T (TLS), C (compressed)\n");
    return 0;
}

/* ---- segments ---------------------------------------------------------- */

static int cmd_segments(const char *path) {
    ElfImage img = ElfImage();
    size_t i;
    if (open_image(path, &img) != 0) {
        return 1;
    }
    printf("Elf file type is %s\n", image_type_text(&img));
    printf("Entry point 0x%llx\n", (unsigned long long)img.e_entry);
    if (img.seg_count == 0) {
        printf("There are no program headers in this file.\n");
        return 0;
    }
    printf("There are %zu program headers, starting at offset %llu\n\n", img.seg_count,
           (unsigned long long)img.e_phoff);
    printf("Program Headers:\n");
    printf("  %-15s %-9s %-18s %-18s %-9s %-9s %-4s %s\n", "Type", "Offset", "VirtAddr", "PhysAddr", "FileSiz",
           "MemSiz", "Flg", "Align");
    for (i = 0; i < img.seg_count; i++) {
        ElfSegment *p = &img.segs[i];
        char kbuf[40];
        char fbuf[8];
        elf_segment_flags_str(p->flags, fbuf, sizeof(fbuf));
        printf("  %-15s 0x%06llx 0x%016llx 0x%016llx 0x%06llx 0x%06llx %-4s 0x%llx\n",
               segment_kind_text(p->type, kbuf, sizeof(kbuf)), (unsigned long long)p->offset,
               (unsigned long long)p->vaddr, (unsigned long long)p->paddr, (unsigned long long)p->filesz,
               (unsigned long long)p->memsz, fbuf, (unsigned long long)p->align);
    }
    return 0;
}

/* ---- symbols ----------------------------------------------------------- */

static void ndx_text(uint16_t shndx, char *buf, size_t bufsz) {
    if (shndx == SHN_UNDEF)
        snprintf(buf, bufsz, "UND");
    else if (shndx == SHN_ABS)
        snprintf(buf, bufsz, "ABS");
    else if (shndx == SHN_COMMON)
        snprintf(buf, bufsz, "COM");
    else if (shndx >= SHN_LORESERVE)
        snprintf(buf, bufsz, "RSV[0x%x]", (unsigned)shndx);
    else
        snprintf(buf, bufsz, "%u", (unsigned)shndx);
}

static int print_symbol_table(ElfImage *img, size_t idx);

static int cmd_symbols(const char *path, int mode) {
    /* mode: 0 both, 1 symtab only, 2 dynsym only */
    ElfImage img = ElfImage();
    size_t i;
    int printed = 0;
    if (open_image(path, &img) != 0) {
        return 1;
    }
    for (i = 0; i < img.sec_count; i++) {
        if (img.secs[i].type == SHT_SYMTAB && mode != 2) {
            if (print_symbol_table(&img, i) != 0) {
                        return 1;
            }
            printed = 1;
        } else if (img.secs[i].type == SHT_DYNSYM && mode != 1) {
            if (print_symbol_table(&img, i) != 0) {
                        return 1;
            }
            printed = 1;
        }
    }
    if (!printed) {
        fprintf(stderr, "%s: no symbol tables in %s\n", CELF_PROGRAM, path);
        return 1;
    }
    return 0;
}

static int print_symbol_table(ElfImage *img, size_t idx) {
    ElfSection *s = &img->secs[idx];
    ElfSymbol * CPLUS_NULLABLE items;
    size_t count = 0;
    size_t i;
    items = img->read_symbol_table(idx, &count);
    if (items == (ElfSymbol *)0) {
        fprintf(stderr, "%s: %s\n", CELF_PROGRAM, img->last_error());
        return -1;
    }
    printf("Symbol table '%s' contains %zu entries:\n", s->name, count);
    printf("   Num:    Value          Size Type    Bind   Vis        Ndx Name\n");
    for (i = 0; i < count; i++) {
        ElfSymbol *sym = &items[i];
        char nbuf[32];
        const char * CPLUS_NULLABLE tname = elf_symbol_type_name((uint8_t)(sym->info & 0x0fu));
        const char * CPLUS_NULLABLE bname = elf_symbol_bind_name((uint8_t)(sym->info >> 4));
        const char * CPLUS_NULLABLE vname = elf_symbol_vis_name((uint8_t)(sym->other & 0x03u));
        char tbuf[24];
        char bbuf[24];
        char vbuf[24];
        ndx_text(sym->shndx, nbuf, sizeof(nbuf));
        if (tname == (const char *)0) {
            snprintf(tbuf, sizeof(tbuf), "TYPE_%u", (unsigned)(sym->info & 0x0fu));
            tname = tbuf;
        }
        if (bname == (const char *)0) {
            snprintf(bbuf, sizeof(bbuf), "BIND_%u", (unsigned)(sym->info >> 4));
            bname = bbuf;
        }
        if (vname == (const char *)0) {
            snprintf(vbuf, sizeof(vbuf), "VIS_%u", (unsigned)(sym->other & 0x03u));
            vname = vbuf;
        }
        printf("  %5zu: %016llx %5llu %-7s %-6s %-10s %-4s %s\n", i, (unsigned long long)sym->value,
               (unsigned long long)sym->size, tname, bname, vname, nbuf, sym->name);
    }
    stdlib_release(items);
    return 0;
}

/* ---- relocations ------------------------------------------------------- */

static int cmd_relocs(const char *path, int dyn_only) {
    ElfImage img = ElfImage();
    size_t i;
    int printed = 0;
    if (open_image(path, &img) != 0) {
        return 1;
    }
    for (i = 0; i < img.sec_count; i++) {
        ElfSection *s = &img.secs[i];
        ElfReloc *items = (ElfReloc *)0;
        size_t count = 0;
        size_t k;
        if (s->type != SHT_RELA && s->type != SHT_REL)
            continue;
        if (dyn_only) {
            if (s->link >= img.sec_count || img.secs[s->link].type != SHT_DYNSYM)
                continue;
        }
        if (img.read_reloc_table(i, &items, &count) != 0) {
            fprintf(stderr, "%s: %s\n", CELF_PROGRAM, img.last_error());
                return 1;
        }
        if (items == (ElfReloc *)0) {
            fprintf(stderr, "%s: out of memory\n", CELF_PROGRAM);
            return 1;
        }
        printf("Relocation section '%s' at offset 0x%llx contains %zu entries:\n", s->name,
               (unsigned long long)s->offset, count);
        printf("  Offset          Info              Type                       Sym.Idx     Sym.Name + Addend\n");
        for (k = 0; k < count; k++) {
            ElfReloc *r = &items[k];
            const char * CPLUS_NULLABLE tname = elf_reloc_type_name(img.e_machine, r->type);
            char tbuf[40];
            uint64_t info = ((uint64_t)r->sym << 32) | (uint64_t)r->type;
            if (tname == (const char *)0) {
                snprintf(tbuf, sizeof(tbuf), "R_UNKNOWN(%u)", r->type);
                tname = tbuf;
            }
            if (r->has_addend)
                printf("%016llx  %016llx  %-26s %011llu %s + %lld\n", (unsigned long long)r->offset,
                       (unsigned long long)info, tname, (unsigned long long)r->sym, r->sym_name,
                       (long long)r->addend);
            else
                printf("%016llx  %016llx  %-26s %011llu %s\n", (unsigned long long)r->offset,
                       (unsigned long long)info, tname, (unsigned long long)r->sym, r->sym_name);
        }
        printf("\n");
        stdlib_release(items);
        printed = 1;
    }
    if (!printed) {
        fprintf(stderr, "%s: no relocation tables in %s\n", CELF_PROGRAM, path);
        return 1;
    }
    return 0;
}

/* ---- dynamic ----------------------------------------------------------- */

static int cmd_dynamic(const char *path) {
    ElfImage img = ElfImage();
    ElfDynEntry *items = (ElfDynEntry *)0;
    size_t count = 0;
    size_t i;
    size_t idx;
    if (open_image(path, &img) != 0) {
        return 1;
    }
    if (img.read_dynamic(&items, &count) != 0) {
        fprintf(stderr, "%s: %s\n", CELF_PROGRAM, img.last_error());
        return 1;
    }
    if (items == (ElfDynEntry *)0) {
        fprintf(stderr, "%s: out of memory\n", CELF_PROGRAM);
        return 1;
    }
    idx = img.find_section_kind(SHT_DYNAMIC, 0);
    printf("Dynamic section at offset 0x%llx contains %zu entries:\n", (unsigned long long)img.secs[idx].offset,
           count);
    printf("  Tag                Type                 Name/Value\n");
    for (i = 0; i < count; i++) {
        ElfDynEntry *d = &items[i];
        const char * CPLUS_NULLABLE name = elf_dynamic_tag_name(d->tag);
        char nbuf[40];
        if (name == (const char *)0) {
            if (d->tag >= 0)
                snprintf(nbuf, sizeof(nbuf), "UNKNOWN_0x%llx", (unsigned long long)d->tag);
            else
                snprintf(nbuf, sizeof(nbuf), "UNKNOWN_0x%llx", (unsigned long long)d->tag);
            name = nbuf;
        }
        if (d->text[0] != '\0')
            printf(" 0x%016llx (%s) %s\n", (unsigned long long)d->tag, name, d->text);
        else
            printf(" 0x%016llx (%s) 0x%llx\n", (unsigned long long)d->tag, name, (unsigned long long)d->value);
    }
    stdlib_release(items);
    return 0;
}

/* ---- notes ------------------------------------------------------------- */

static int cmd_notes(const char *path) {
    ElfImage img = ElfImage();
    size_t i;
    int found = 0;
    if (open_image(path, &img) != 0) {
        return 1;
    }
    for (i = 0; i < img.sec_count; i++) {
        ElfSection *s = &img.secs[i];
        size_t off;
        size_t end;
        if (s->type != SHT_NOTE)
            continue;
        found = 1;
        printf("Displaying notes found in: %s\n", s->name[0] ? s->name : "<unnamed>");
        printf("  Owner                 Data size  Description\n");
        if (!img.has((size_t)s->offset, (size_t)s->size)) {
            fprintf(stderr, "%s: note section '%s' lies outside the file\n", CELF_PROGRAM, s->name);
                return 1;
        }
        off = (size_t)s->offset;
        end = off + (size_t)s->size;
        while (off + 12 <= end) {
            uint32_t namesz = img.u32(off);
            uint32_t descsz = img.u32(off + 4);
            uint32_t ntype = img.u32(off + 8);
            size_t name_off = off + 12;
            size_t desc_off;
            size_t next;
            char owner[64];
            size_t on = 0;
            if ((uint64_t)name_off + (uint64_t)namesz > (uint64_t)end)
                break;
            while (on + 1 < sizeof(owner) && on < (size_t)namesz && img.data[name_off + on] != 0) {
                unsigned char c = img.data[name_off + on];
                owner[on] = (c >= 32 && c < 127) ? (char)c : '?';
                on++;
            }
            owner[on] = '\0';
            desc_off = (name_off + namesz + 3u) & ~(size_t)3u;
            if ((uint64_t)desc_off + (uint64_t)descsz > (uint64_t)end)
                break;
            next = (desc_off + descsz + 3u) & ~(size_t)3u;
            printf("  %-21s 0x%08x ", owner, descsz);
            if (strcmp(owner, "GNU") == 0 && ntype == NT_GNU_BUILD_ID) {
                uint32_t k;
                printf("NT_GNU_BUILD_ID (unique build ID bitstring)\n    Build ID: ");
                for (k = 0; k < descsz; k++)
                    printf("%02x", (unsigned)img.data[desc_off + k]);
                printf("\n");
            } else if (strcmp(owner, "GNU") == 0 && ntype == NT_GNU_ABI_TAG) {
                if (descsz >= 16) {
                    uint32_t os = img.u32(desc_off);
                    const char *osname = os == 0 ? "Linux" : os == 1 ? "Hurd" : os == 2 ? "Solaris" : os == 3 ? "FreeBSD" : "?";
                    printf("NT_GNU_ABI_TAG (ABI version tag)\n    OS: %s, ABI: %u.%u.%u\n", osname,
                           img.u32(desc_off + 4), img.u32(desc_off + 8), img.u32(desc_off + 12));
                } else {
                    printf("NT_GNU_ABI_TAG (short descriptor)\n");
                }
            } else if (strcmp(owner, "GNU") == 0 && ntype == NT_GNU_PROPERTY_TYPE_0) {
                uint32_t k;
                printf("NT_GNU_PROPERTY_TYPE_0\n    Properties: ");
                for (k = 0; k < descsz && k < 32; k++)
                    printf("%02x", (unsigned)img.data[desc_off + k]);
                if (descsz > 32)
                    printf("...");
                printf("\n");
            } else {
                uint32_t k;
                printf("Unknown note type (0x%x)  Description: ", ntype);
                for (k = 0; k < descsz && k < 16; k++)
                    printf("%02x", (unsigned)img.data[desc_off + k]);
                if (descsz > 16)
                    printf("...");
                printf("\n");
            }
            if (next <= off)
                break;
            off = next;
        }
    }
    if (!found) {
        fprintf(stderr, "%s: no note sections in %s\n", CELF_PROGRAM, path);
        return 1;
    }
    return 0;
}

/* ---- strings ----------------------------------------------------------- */

static void scan_range(ElfImage *img, size_t off, size_t len, size_t min_len, const char * CPLUS_NULLABLE label, size_t *found) {
    size_t i = 0;
    if (!img->has(off, len))
        return;
    while (i < len) {
        size_t start;
        size_t n = 0;
        while (i < len) {
            unsigned char c = img->data[off + i];
            if (c >= 32 && c < 127)
                break;
            i++;
        }
        start = i;
        while (i < len) {
            unsigned char c = img->data[off + i];
            if (c < 32 || c >= 127)
                break;
            i++;
        }
        n = i - start;
        if (n >= min_len) {
            char buf[256];
            size_t copy = n < sizeof(buf) - 1 ? n : sizeof(buf) - 1;
            memcpy(buf, img->data + off + start, copy);
            buf[copy] = '\0';
            if (label != (const char *)0)
                printf("%-16s ", label);
            printf("%08llx  %s\n", (unsigned long long)(off + start), buf);
            (*found)++;
        }
    }
}

static int cmd_strings(const char *path, const char * CPLUS_NULLABLE section, size_t min_len) {
    ElfImage img = ElfImage();
    size_t found = 0;
    if (open_image(path, &img) != 0) {
        return 1;
    }
    if (section != (const char *)0) {
        size_t idx = img.find_section(section);
        if (idx >= img.sec_count) {
            fprintf(stderr, "%s: no section named '%s'\n", CELF_PROGRAM, section);
                return 1;
        }
        if (img.secs[idx].type == SHT_NOBITS) {
            fprintf(stderr, "%s: section '%s' has no file data\n", CELF_PROGRAM, section);
                return 1;
        }
        scan_range(&img, (size_t)img.secs[idx].offset, (size_t)img.secs[idx].size, min_len, section, &found);
    } else {
        scan_range(&img, 0, img.size, min_len, (const char *)0, &found);
    }
    return 0;
}

/* ---- dump -------------------------------------------------------------- */

static int cmd_dump(const char *path, const char * CPLUS_NULLABLE section, uint64_t off, uint64_t length, int has_length, int raw) {
    ElfImage img = ElfImage();
    size_t idx;
    uint64_t size;
    uint64_t n;
    uint64_t i;
    if (open_image(path, &img) != 0) {
        return 1;
    }
    if (section == (const char *)0) {
        fprintf(stderr, "%s: dump requires --section NAME\n", CELF_PROGRAM);
        return 2;
    }
    idx = img.find_section(section);
    if (idx >= img.sec_count) {
        fprintf(stderr, "%s: no section named '%s'\n", CELF_PROGRAM, section);
        return 1;
    }
    if (img.secs[idx].type == SHT_NOBITS) {
        fprintf(stderr, "%s: section '%s' has no file data (SHT_NOBITS)\n", CELF_PROGRAM, section);
        return 1;
    }
    size = img.secs[idx].size;
    if (off > size) {
        fprintf(stderr, "%s: --offset %llu is past the end of section '%s' (%llu bytes)\n", CELF_PROGRAM,
                (unsigned long long)off, section, (unsigned long long)size);
        return 1;
    }
    if (has_length) {
        if (length > size - off) {
            fprintf(stderr, "%s: --length %llu runs past the end of section '%s' (%llu bytes)\n", CELF_PROGRAM,
                    (unsigned long long)length, section, (unsigned long long)(size - off));
                return 1;
        }
        n = length;
    } else {
        n = size - off;
    }
    if (!img.has((size_t)(img.secs[idx].offset + off), (size_t)n)) {
        fprintf(stderr, "%s: section '%s' data lies outside the file\n", CELF_PROGRAM, section);
        return 1;
    }
    if (raw) {
        for (i = 0; i < n; i++)
            printf("%s%02x", i == 0 ? "" : " ", (unsigned)img.data[img.secs[idx].offset + off + i]);
        printf("\n");
        return 0;
    }
    printf("Contents of section %s:\n", section);
    i = 0;
    while (i < n) {
        uint64_t line = n - i < 16 ? n - i : 16;
        uint64_t addr;
        uint64_t k;
        char ascii[17];
        if ((img.secs[idx].flags & SHF_ALLOC) != 0)
            addr = img.secs[idx].addr + off + i;
        else
            addr = off + i;
        printf(" %08llx ", (unsigned long long)addr);
        for (k = 0; k < 16; k++) {
            if (k < line)
                printf("%02x", (unsigned)img.data[img.secs[idx].offset + off + i + k]);
            else
                printf("  ");
            if (k % 4 == 3)
                printf(" ");
        }
        for (k = 0; k < line; k++) {
            unsigned char c = img.data[img.secs[idx].offset + off + i + k];
            ascii[k] = (c >= 32 && c < 127) ? (char)c : '.';
        }
        ascii[line] = '\0';
        printf(" %s\n", ascii);
        i += 16;
    }
    return 0;
}

/* ---- check ------------------------------------------------------------- */

static int cmd_check(const char *path) {
    ElfImage img = ElfImage();
    int errors = 0;
    int warnings = 0;
    if (img.load(path) != 0) {
        fprintf(stderr, "error: %s\n", img.last_error());
        return 1;
    }
    if (img.parse() != 0) {
        if (strstr(img.last_error(), "ELF32") != (char *)0) {
            img.validate(stdout, &errors, &warnings);
        } else {
            printf("error: %s\n", img.last_error());
            errors = 1;
        }
        printf("%s check: %s: %d error(s), %d warning(s)\n", CELF_PROGRAM, path, errors, warnings);
        return 1;
    }
    img.validate(stdout, &errors, &warnings);
    if (errors > 0) {
        printf("%s check: %s: INVALID (%d error(s), %d warning(s))\n", CELF_PROGRAM, path, errors, warnings);
        return 1;
    }
    printf("%s check: %s: ok (ELF64, %zu sections, %zu segments, %d warning(s))\n", CELF_PROGRAM, path,
           img.sec_count, img.seg_count, warnings);
    return 0;
}

/* ---- info -------------------------------------------------------------- */

static int cmd_info(const char *path) {
    ElfImage img = ElfImage();
    int printed;
    size_t i;
    char interp[256];
    if (open_image(path, &img) != 0) {
        return 1;
    }
    printf("file:        %s\n", path);
    printf("size:        %zu bytes\n", img.size);
    printf("format:      ELF64 %s-endian\n", img.big ? "big" : "little");
    printf("type:        %s\n", image_type_text(&img));
    if (elf_machine_name(img.e_machine) != (const char *)0)
        printf("machine:     %s\n", elf_machine_name(img.e_machine));
    else
        printf("machine:     UNKNOWN (%u)\n", (unsigned)img.e_machine);
    printf("entry:       0x%llx\n", (unsigned long long)img.e_entry);
    printf("sections:    %zu\n", img.sec_count);
    printf("segments:    %zu\n", img.seg_count);
    if (img.interp_path(interp, sizeof(interp)) == 0 && interp[0] != '\0')
        printf("interpreter: %s\n", interp);
    /* dynamic summary */
    {
        ElfDynEntry *items = (ElfDynEntry *)0;
        size_t count = 0;
        if (img.read_dynamic(&items, &count) == 0) {
            size_t k;
            int first;
            first = 1;
            for (k = 0; k < count; k++) {
                if (items[k].tag == DT_NEEDED) {
                    const char *b = strchr(items[k].text, '[');
                    char lib[128];
                    size_t n = 0;
                    if (b == (const char *)0)
                        continue;
                    b++;
                    while (b[n] != '\0' && b[n] != ']' && n + 1 < sizeof(lib)) {
                        lib[n] = b[n];
                        n++;
                    }
                    lib[n] = '\0';
                    printf("%s%s", first ? "needed:      " : ", ", lib);
                    first = 0;
                }
            }
            if (!first)
                printf("\n");
            stdlib_release(items);
        }
    }
    /* symbol and relocation counts */
    {
        size_t symtab = 0;
        size_t dynsym = 0;
        size_t relocs = 0;
        for (i = 0; i < img.sec_count; i++) {
            ElfSection *s = &img.secs[i];
            if (s->type == SHT_SYMTAB)
                symtab = (size_t)(s->size / ELF64_SYM_SIZE);
            else if (s->type == SHT_DYNSYM)
                dynsym = (size_t)(s->size / ELF64_SYM_SIZE);
            else if (s->type == SHT_RELA)
                relocs += (size_t)(s->size / ELF64_RELA_SIZE);
            else if (s->type == SHT_REL)
                relocs += (size_t)(s->size / ELF64_REL_SIZE);
        }
        if (symtab > 0 || dynsym > 0)
            printf("symbols:     .symtab %zu, .dynsym %zu\n", symtab, dynsym);
        if (relocs > 0)
            printf("relocations: %zu\n", relocs);
    }
    printed = 1;
    (void)printed;
    return 0;
}

/* ---- lookup ------------------------------------------------------------ */

static int cmd_lookup(const char *path, const char *name) {
    ElfImage img = ElfImage();
    ElfSymbol sym;
    int from_dyn = 0;
    char nbuf[32];
    if (open_image(path, &img) != 0) {
        return 1;
    }
    if (img.lookup_symbol(name, &sym, &from_dyn) != 0) {
        fprintf(stderr, "%s: symbol '%s' not found in %s\n", CELF_PROGRAM, name, path);
        return 1;
    }
    ndx_text(sym.shndx, nbuf, sizeof(nbuf));
    printf("symbol:     %s\n", sym.name);
    printf("table:      %s\n", from_dyn ? ".dynsym" : ".symtab");
    printf("value:      0x%llx\n", (unsigned long long)sym.value);
    printf("size:       %llu\n", (unsigned long long)sym.size);
    if (elf_symbol_type_name((uint8_t)(sym.info & 0x0fu)) != (const char *)0)
        printf("type:       %s\n", elf_symbol_type_name((uint8_t)(sym.info & 0x0fu)));
    else
        printf("type:       TYPE_%u\n", (unsigned)(sym.info & 0x0fu));
    if (elf_symbol_bind_name((uint8_t)(sym.info >> 4)) != (const char *)0)
        printf("bind:       %s\n", elf_symbol_bind_name((uint8_t)(sym.info >> 4)));
    else
        printf("bind:       BIND_%u\n", (unsigned)(sym.info >> 4));
    if (elf_symbol_vis_name((uint8_t)(sym.other & 0x03u)) != (const char *)0)
        printf("visibility: %s\n", elf_symbol_vis_name((uint8_t)(sym.other & 0x03u)));
    else
        printf("visibility: VIS_%u\n", (unsigned)(sym.other & 0x03u));
    printf("section:    %s", nbuf);
    if (sym.shndx > 0 && sym.shndx < img.sec_count)
        printf(" (%s)", img.secs[sym.shndx].name);
    printf("\n");
    return 0;
}

/* ---- write / patch ----------------------------------------------------- */

static int cmd_write(int argc, char **argv) {
    const char * CPLUS_NULLABLE kind = (const char *)0;
    const char *arch = "x86_64";
    const char * CPLUS_NULLABLE out = (const char *)0;
    const char *message = "hello from celf\n";
    char err[256];
    int i;
    for (i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--arch") == 0 && i + 1 < argc) {
            arch = argv_str(argv, ++i);
        } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            out = argv_str(argv, ++i);
        } else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
            out = argv_str(argv, ++i);
        } else if (strcmp(argv[i], "--message") == 0 && i + 1 < argc) {
            message = argv_str(argv, ++i);
        } else if (strcmp(argv[i], "--help") == 0) {
            printf("usage: celf write exec|obj --arch x86_64|aarch64 -o OUT [--message TEXT]\n");
            return 0;
        } else if (kind == (const char *)0) {
            kind = argv_str(argv, i);
        } else {
            fprintf(stderr, "%s: unexpected argument '%s'\n", CELF_PROGRAM, argv[i]);
            return 2;
        }
    }
    if (kind == (const char *)0) {
        fprintf(stderr, "%s: write needs a kind (exec|obj) and -o OUT\n", CELF_PROGRAM);
        return 2;
    }
    if (out == (const char *)0) {
        fprintf(stderr, "%s: write needs a kind (exec|obj) and -o OUT\n", CELF_PROGRAM);
        return 2;
    }
    err[0] = '\0';
    if (strcmp(kind, "exec") == 0) {
        if (celf_write_exec(out, arch, message, err, sizeof(err)) != 0) {
            fprintf(stderr, "%s: %s\n", CELF_PROGRAM, err);
            return 1;
        }
        printf("wrote ELF64 %s executable %s\n", arch, out);
        return 0;
    }
    if (strcmp(kind, "obj") == 0) {
        if (strcmp(message, "hello from celf\n") != 0) {
            fprintf(stderr, "%s: --message only applies to write exec\n", CELF_PROGRAM);
            return 2;
        }
        if (celf_write_obj(out, arch, err, sizeof(err)) != 0) {
            fprintf(stderr, "%s: %s\n", CELF_PROGRAM, err);
            return 1;
        }
        printf("wrote ELF64 %s relocatable object %s\n", arch, out);
        return 0;
    }
    fprintf(stderr, "%s: unknown write kind '%s' (use exec or obj)\n", CELF_PROGRAM, kind);
    return 2;
}

static int cmd_patch(int argc, char **argv) {
    const char * CPLUS_NULLABLE file = (const char *)0;
    const char * CPLUS_NULLABLE section = (const char *)0;
    const char * CPLUS_NULLABLE out = (const char *)0;
    const char * CPLUS_NULLABLE hex = (const char *)0;
    uint64_t off = 0;
    uint64_t entry = 0;
    int set_entry = 0;
    int in_place = 0;
    unsigned char bytes[4096];
    size_t nbytes = 0;
    char err[256];
    int i;
    for (i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--section") == 0 && i + 1 < argc) {
            section = argv_str(argv, ++i);
        } else if (strcmp(argv[i], "--offset") == 0 && i + 1 < argc) {
            if (parse_u64(argv[++i], &off) != 0) {
                fprintf(stderr, "%s: invalid --offset value\n", CELF_PROGRAM);
                return 2;
            }
        } else if (strcmp(argv[i], "--hex") == 0 && i + 1 < argc) {
            hex = argv_str(argv, ++i);
        } else if (strcmp(argv[i], "--entry") == 0 && i + 1 < argc) {
            if (parse_u64(argv[++i], &entry) != 0) {
                fprintf(stderr, "%s: invalid --entry value\n", CELF_PROGRAM);
                return 2;
            }
            set_entry = 1;
        } else if ((strcmp(argv[i], "-o") == 0 || strcmp(argv[i], "--out") == 0) && i + 1 < argc) {
            out = argv_str(argv, ++i);
        } else if (strcmp(argv[i], "--in-place") == 0) {
            in_place = 1;
        } else if (strcmp(argv[i], "--help") == 0) {
            printf("usage: celf patch FILE [--section S --offset N --hex BYTES] [--entry ADDR] (-o OUT | --in-place)\n");
            return 0;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "%s: unknown option '%s'\n", CELF_PROGRAM, argv[i]);
            return 2;
        } else if (file == (const char *)0) {
            file = argv_str(argv, i);
        } else {
            fprintf(stderr, "%s: unexpected argument '%s'\n", CELF_PROGRAM, argv[i]);
            return 2;
        }
    }
    if (file == (const char *)0) {
        fprintf(stderr, "%s: patch needs an input FILE\n", CELF_PROGRAM);
        return 2;
    }
    if (hex == (const char *)0 && !set_entry) {
        fprintf(stderr, "%s: patch needs --hex BYTES and/or --entry ADDR\n", CELF_PROGRAM);
        return 2;
    }
    if (in_place && out != (const char *)0) {
        fprintf(stderr, "%s: use either --out or --in-place, not both\n", CELF_PROGRAM);
        return 2;
    }
    if (!in_place && out == (const char *)0) {
        fprintf(stderr, "%s: patch needs an output (--out FILE or --in-place)\n", CELF_PROGRAM);
        return 2;
    }
    if (hex != (const char *)0) {
        if (section == (const char *)0) {
            fprintf(stderr, "%s: --hex needs --section NAME\n", CELF_PROGRAM);
            return 2;
        }
        if (parse_hex_bytes(hex, bytes, sizeof(bytes), &nbytes) != 0) {
            fprintf(stderr, "%s: invalid --hex value '%s' (expected hex byte pairs)\n", CELF_PROGRAM, hex);
            return 2;
        }
    }
    err[0] = '\0';
    if (celf_patch_file(file, section, section != (const char *)0, off, bytes, nbytes, out, in_place, set_entry,
                        entry, err, sizeof(err)) != 0) {
        fprintf(stderr, "%s: %s\n", CELF_PROGRAM, err);
        return 1;
    }
    printf("patched %s\n", in_place ? file : out);
    return 0;
}

/* ---- selftest ---------------------------------------------------------- */

static int selftest_tmp(char *buf, size_t bufsz) {
    const char *tmp = getenv("TMPDIR");
    int fd;
    if (tmp == (const char *)0 || tmp[0] == '\0')
        tmp = "/tmp";
    snprintf(buf, bufsz, "%s/celf-selftest-XXXXXX", tmp);
    fd = mkstemp(buf);
    if (fd < 0)
        return -1;
    close(fd);
    return 0;
}

static int st_check(int cond, const char *label, int *pass, int *total) {
    (*total)++;
    if (cond) {
        (*pass)++;
        return 1;
    }
    fprintf(stderr, "  selftest FAIL: %s\n", label);
    return 0;
}

static int selftest_read_file(const char *path, unsigned char *out, size_t cap, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    size_t n;
    if (f == (FILE *)0)
        return -1;
    n = fread(out, 1, cap, f);
    fclose(f);
    *out_len = n;
    return 0;
}

static int selftest_write_file(const char *path, const unsigned char *bytes, size_t len) {
    char err[128];
    return celf_save_file(path, bytes, len, err, sizeof(err));
}

static int celf_selftest(void) {
    int pass = 0;
    int total = 0;
    char p_exec[512];
    char p_exec2[512];
    char p_obj[512];
    char p_obj2[512];
    char p_bad[512];
    char err[256];
    char *paths[5];
    int k;
    FILE *sink;
    ElfImage img = ElfImage();

    for (k = 0; k < 5; k++) {
        paths[k] = (char *)0;
        p_exec[k] = '\0';
    }
    p_exec[0] = '\0';
    p_exec2[0] = '\0';
    p_obj[0] = '\0';
    p_obj2[0] = '\0';
    p_bad[0] = '\0';
    if (selftest_tmp(p_exec, sizeof(p_exec)) != 0 || selftest_tmp(p_exec2, sizeof(p_exec2)) != 0 ||
        selftest_tmp(p_obj, sizeof(p_obj)) != 0 || selftest_tmp(p_obj2, sizeof(p_obj2)) != 0 ||
        selftest_tmp(p_bad, sizeof(p_bad)) != 0) {
        fprintf(stderr, "selftest: cannot create temporary files\n");
        return 1;
    }
    paths[0] = p_exec;
    paths[1] = p_exec2;
    paths[2] = p_obj;
    paths[3] = p_obj2;
    paths[4] = p_bad;
    sink = fopen("/dev/null", "w");
    if (sink == (FILE *)0)
        sink = stdout;

    /* 1. write + parse x86-64 executable */
    err[0] = '\0';
    st_check(celf_write_exec(p_exec, "x86_64", "selftest hello\n", err, sizeof(err)) == 0, "write exec x86_64", &pass,
             &total);
    {
        int loaded = img.load(p_exec) == 0 && img.parse() == 0;
        st_check(loaded, "parse exec x86_64", &pass, &total);
        st_check(img.e_type == ET_EXEC && img.e_machine == EM_X86_64, "exec x86_64 type/machine", &pass, &total);
        st_check(img.e_entry == CELF_TEXT_VADDR, "exec x86_64 entry point", &pass, &total);
        st_check(img.sec_count == 6 && img.seg_count == 3, "exec x86_64 section/segment counts", &pass, &total);
        {
            size_t ti = img.find_section(".text");
            size_t ri = img.find_section(".rodata");
            st_check(ti < img.sec_count && ri < img.sec_count, "exec x86_64 .text/.rodata present", &pass, &total);
            st_check(ti < img.sec_count && img.u8((size_t)img.secs[ti].offset) == 0xb8 &&
                         img.u8((size_t)img.secs[ti].offset + 1) == 0x01,
                     "exec x86_64 .text starts with mov eax,1", &pass, &total);
            st_check(ri < img.sec_count && img.secs[ri].size == 15, "exec x86_64 message length", &pass, &total);
        }
        {
            ElfSymbol *syms = (ElfSymbol *)0;
            size_t scount = 0;
            size_t si = img.find_section_kind(SHT_SYMTAB, 0);
            syms = si < img.sec_count ? img.read_symbol_table(si, &scount) : (ElfSymbol *)0;
            int ok = syms != (ElfSymbol *)0 && scount == 3 &&
                     strcmp(syms[1].name, "_start") == 0 && strcmp(syms[2].name, "message") == 0;
            st_check(ok, "exec x86_64 symbols", &pass, &total);
            if (syms != (ElfSymbol *)0)
                stdlib_release(syms);
        }
        {
            int e = 0;
            int w = 0;
            img.validate(sink, &e, &w);
            st_check(e == 0, "exec x86_64 validates cleanly", &pass, &total);
        }
        img.drop();
    }

    /* 2. write + parse AArch64 executable */
    err[0] = '\0';
    st_check(celf_write_exec(p_exec2, "aarch64", "hello arm\n", err, sizeof(err)) == 0, "write exec aarch64",
             &pass, &total);
    {
        int loaded = img.load(p_exec2) == 0 && img.parse() == 0;
        size_t ti;
        st_check(loaded && img.e_machine == EM_AARCH64 && img.e_type == ET_EXEC, "exec aarch64 type/machine", &pass,
                 &total);
        ti = loaded ? img.find_section(".text") : img.sec_count;
        st_check(ti < img.sec_count && img.u32((size_t)img.secs[ti].offset) == 0xd2800020u,
                 "exec aarch64 first instruction is movz x0,#1", &pass, &total);
        {
            int e = 0;
            int w = 0;
            img.validate(sink, &e, &w);
            st_check(e == 0, "exec aarch64 validates cleanly", &pass, &total);
        }
        img.drop();
    }

    /* 3. object writer x86-64: symbols + relocations */
    err[0] = '\0';
    st_check(celf_write_obj(p_obj, "x86_64", err, sizeof(err)) == 0, "write obj x86_64", &pass, &total);
    {
        int loaded = img.load(p_obj) == 0 && img.parse() == 0;
        st_check(loaded && img.e_type == ET_REL && img.e_machine == EM_X86_64, "obj x86_64 type/machine", &pass,
                 &total);
        st_check(loaded && img.sec_count == 7, "obj x86_64 has 7 sections", &pass, &total);
        {
            ElfSymbol *syms = (ElfSymbol *)0;
            size_t scount = 0;
            size_t si = loaded ? img.find_section_kind(SHT_SYMTAB, 0) : img.sec_count;
            syms = si < img.sec_count ? img.read_symbol_table(si, &scount) : (ElfSymbol *)0;
            int ok = syms != (ElfSymbol *)0 && scount == 6;
            if (ok) {
                ok = strcmp(syms[3].name, "celf_hello") == 0 && syms[3].size == 18 &&
                     strcmp(syms[4].name, "greeting") == 0 && strcmp(syms[5].name, "puts") == 0 &&
                     syms[5].shndx == SHN_UNDEF;
            }
            st_check(ok, "obj x86_64 symbols", &pass, &total);
            if (syms != (ElfSymbol *)0)
                stdlib_release(syms);
        }
        {
            ElfReloc *rels = (ElfReloc *)0;
            size_t rcount = 0;
            size_t ri = loaded ? img.find_section(".rela.text") : img.sec_count;
            int ok = ri < img.sec_count && img.read_reloc_table(ri, &rels, &rcount) == 0 && rcount == 2;
            if (ok) {
                const char *t0 = elf_reloc_type_name(EM_X86_64, rels[0].type);
                const char *t1 = elf_reloc_type_name(EM_X86_64, rels[1].type);
                ok = t0 != (const char *)0 && t1 != (const char *)0 && strcmp(t0, "R_X86_64_PC32") == 0 &&
                     strcmp(t1, "R_X86_64_PLT32") == 0 && strcmp(rels[0].sym_name, "greeting") == 0 &&
                     strcmp(rels[1].sym_name, "puts") == 0 && rels[0].addend == -4;
            }
            st_check(ok, "obj x86_64 relocations", &pass, &total);
            if (rels != (ElfReloc *)0)
                stdlib_release(rels);
        }
        {
            int e = 0;
            int w = 0;
            if (loaded)
                img.validate(sink, &e, &w);
            st_check(loaded && e == 0, "obj x86_64 validates cleanly", &pass, &total);
        }
        /* patch .text bytes into a copy and re-read */
        err[0] = '\0';
        {
            unsigned char patch[2];
            patch[0] = 0xb8;
            patch[1] = 0x2a;
            st_check(celf_patch_file(p_obj, ".text", 1, 12, patch, 2, p_obj2, 0, 0, 0, err, sizeof(err)) == 0,
                     "patch obj bytes", &pass, &total);
            {
                ElfImage after = ElfImage();
                size_t ti;
                int ok = after.load(p_obj2) == 0 && after.parse() == 0;
                ti = ok ? after.find_section(".text") : after.sec_count;
                st_check(ok && ti < after.sec_count && after.u8((size_t)after.secs[ti].offset + 12) == 0xb8 &&
                             after.u8((size_t)after.secs[ti].offset + 13) == 0x2a,
                         "patched bytes are visible after re-read", &pass, &total);
                after.drop();
            }
            {
                ElfImage orig = ElfImage();
                size_t ti;
                int ok = orig.load(p_obj) == 0 && orig.parse() == 0;
                ti = ok ? orig.find_section(".text") : orig.sec_count;
                st_check(ok && ti < orig.sec_count && orig.u8((size_t)orig.secs[ti].offset + 12) == 0xb8 &&
                             orig.u8((size_t)orig.secs[ti].offset + 13) == 0x2a,
                         "source object is untouched by patch", &pass, &total);
                orig.drop();
            }
        }
        img.drop();
    }

    /* 4. AArch64 object relocations */
    err[0] = '\0';
    st_check(celf_write_obj(p_exec, "aarch64", err, sizeof(err)) == 0, "write obj aarch64", &pass, &total);
    {
        int loaded = img.load(p_exec) == 0 && img.parse() == 0;
        ElfReloc *rels = (ElfReloc *)0;
        size_t rcount = 0;
        size_t ri = loaded ? img.find_section(".rela.text") : img.sec_count;
        int ok;
        st_check(loaded && img.e_machine == EM_AARCH64 && img.e_type == ET_REL, "obj aarch64 type/machine", &pass,
                 &total);
        ok = ri < img.sec_count && img.read_reloc_table(ri, &rels, &rcount) == 0 && rcount == 3;
        if (ok) {
            const char *t0 = elf_reloc_type_name(EM_AARCH64, rels[0].type);
            const char *t1 = elf_reloc_type_name(EM_AARCH64, rels[1].type);
            const char *t2 = elf_reloc_type_name(EM_AARCH64, rels[2].type);
            ok = t0 != (const char *)0 && t1 != (const char *)0 && t2 != (const char *)0 &&
                 strcmp(t0, "R_AARCH64_ADR_PREL_PG_HI21") == 0 &&
                 strcmp(t1, "R_AARCH64_ADD_ABS_LO12_NC") == 0 && strcmp(t2, "R_AARCH64_CALL26") == 0 &&
                 strcmp(rels[1].sym_name, "greeting") == 0 && strcmp(rels[2].sym_name, "puts") == 0;
        }
        st_check(ok, "obj aarch64 relocations", &pass, &total);
        if (rels != (ElfReloc *)0)
            stdlib_release(rels);
        {
            int e = 0;
            int w = 0;
            if (loaded)
                img.validate(sink, &e, &w);
            st_check(loaded && e == 0, "obj aarch64 validates cleanly", &pass, &total);
        }
        img.drop();
    }

    /* 5. patch the entry point of the x86-64 executable */
    err[0] = '\0';
    st_check(celf_patch_file(p_exec, (const char *)0, 0, 0, (const unsigned char *)0, 0, p_bad, 0, 1, 0x401234,
                             err, sizeof(err)) == 0,
             "patch entry point", &pass, &total);
    {
        int ok = img.load(p_bad) == 0 && img.parse() == 0 && img.e_entry == 0x401234;
        st_check(ok, "patched entry point reads back", &pass, &total);
        img.drop();
    }

    /* 6. negative cases: bad magic, truncation, ELF32, corrupt section offset */
    {
        unsigned char raw[1024];
        size_t raw_len = 0;
        if (selftest_read_file(p_obj, raw, sizeof(raw), &raw_len) == 0 && raw_len > 128) {
            unsigned char bad[1024];
            int failed_parse;
            memcpy(bad, raw, raw_len);
            bad[0] = 'X';
            selftest_write_file(p_bad, bad, raw_len);
            failed_parse = img.load(p_bad) == 0 && img.parse() != 0;
            st_check(failed_parse, "bad magic is rejected", &pass, &total);
            img.drop();

            selftest_write_file(p_bad, raw, 32);
            failed_parse = img.load(p_bad) == 0 && img.parse() != 0;
            st_check(failed_parse, "truncated header is rejected", &pass, &total);
            img.drop();

            memcpy(bad, raw, raw_len);
            bad[EI_CLASS] = ELFCLASS32;
            selftest_write_file(p_bad, bad, raw_len);
            failed_parse = img.load(p_bad) == 0 && img.parse() != 0;
            st_check(failed_parse, "ELF32 file is rejected with a clear error", &pass, &total);
            img.drop();

            memcpy(bad, raw, raw_len);
            /* section 1 header sits at e_shoff + 64; sh_offset is at +24 */
            {
                uint64_t shoff = 0;
                size_t k;
                for (k = 0; k < 8; k++)
                    shoff |= (uint64_t)raw[40 + k] << (8 * k);
                if (shoff + 64 + 24 + 8 <= raw_len) {
                    uint64_t huge = 0x7fffffffull;
                    for (k = 0; k < 8; k++)
                        bad[shoff + 64 + 24 + k] = (unsigned char)((huge >> (8 * k)) & 0xff);
                }
            }
            selftest_write_file(p_bad, bad, raw_len);
            if (img.load(p_bad) == 0 && img.parse() == 0) {
                int e = 0;
                int w = 0;
                img.validate(sink, &e, &w);
                st_check(e > 0, "corrupt section offset is reported by validate", &pass, &total);
            } else {
                st_check(1, "corrupt section offset rejected at parse", &pass, &total);
            }
            img.drop();
        } else {
            st_check(0, "selftest could read the generated object", &pass, &total);
        }
    }

    if (sink != stdout)
        fclose(sink);
    for (k = 0; k < 5; k++) {
        if (paths[k][0] != '\0')
            unlink(paths[k]);
    }
    printf("celf selftest: %d/%d checks passed\n", pass, total);
    return pass == total ? 0 : 1;
}

/* ---- main -------------------------------------------------------------- */

int main(int argc, char **argv) {
    const char *cmd;
    if (argc < 2) {
        print_usage(stderr);
        return 2;
    }
    cmd = argv[1];
    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "help") == 0) {
        print_usage(stdout);
        return 0;
    }
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "version") == 0) {
        printf("%s %s\n", CELF_PROGRAM, CELF_VERSION);
        return 0;
    }
    if (strcmp(cmd, "--selftest") == 0) {
        return celf_selftest();
    }
    if (strcmp(cmd, "write") == 0)
        return cmd_write(argc, argv);
    if (strcmp(cmd, "patch") == 0)
        return cmd_patch(argc, argv);
    if (argc < 3) {
        fprintf(stderr, "%s: %s needs a FILE argument (try --help)\n", CELF_PROGRAM, cmd);
        return 2;
    }
    if (strcmp(cmd, "header") == 0)
        return cmd_header(argv[2]);
    if (strcmp(cmd, "info") == 0)
        return cmd_info(argv[2]);
    if (strcmp(cmd, "sections") == 0)
        return cmd_sections(argv[2]);
    if (strcmp(cmd, "segments") == 0)
        return cmd_segments(argv[2]);
    if (strcmp(cmd, "dynamic") == 0)
        return cmd_dynamic(argv[2]);
    if (strcmp(cmd, "notes") == 0)
        return cmd_notes(argv[2]);
    if (strcmp(cmd, "check") == 0)
        return cmd_check(argv[2]);
    if (strcmp(cmd, "symbols") == 0) {
        int mode = 0;
        if (argc >= 4) {
            if (strcmp(argv[3], "--dyn") == 0)
                mode = 2;
            else if (strcmp(argv[3], "--symtab") == 0)
                mode = 1;
            else {
                fprintf(stderr, "%s: unknown option '%s' for symbols\n", CELF_PROGRAM, argv[3]);
                return 2;
            }
        }
        return cmd_symbols(argv[2], mode);
    }
    if (strcmp(cmd, "relocs") == 0) {
        int dyn_only = 0;
        if (argc >= 4) {
            if (strcmp(argv[3], "--dyn") == 0)
                dyn_only = 1;
            else {
                fprintf(stderr, "%s: unknown option '%s' for relocs\n", CELF_PROGRAM, argv[3]);
                return 2;
            }
        }
        return cmd_relocs(argv[2], dyn_only);
    }
    if (strcmp(cmd, "strings") == 0) {
        const char * CPLUS_NULLABLE section = (const char *)0;
        uint64_t min_len = 4;
        int i;
        for (i = 3; i < argc; i++) {
            if (strcmp(argv[i], "--section") == 0 && i + 1 < argc) {
                section = argv_str(argv, ++i);
            } else if (strcmp(argv[i], "--min") == 0 && i + 1 < argc) {
                if (parse_u64(argv[++i], &min_len) != 0 || min_len == 0) {
                    fprintf(stderr, "%s: invalid --min value\n", CELF_PROGRAM);
                    return 2;
                }
            } else {
                fprintf(stderr, "%s: unknown option '%s' for strings\n", CELF_PROGRAM, argv[i]);
                return 2;
            }
        }
        return cmd_strings(argv[2], section, (size_t)min_len);
    }
    if (strcmp(cmd, "dump") == 0) {
        const char * CPLUS_NULLABLE section = (const char *)0;
        uint64_t off = 0;
        uint64_t length = 0;
        int has_length = 0;
        int raw = 0;
        int i;
        for (i = 3; i < argc; i++) {
            if (strcmp(argv[i], "--section") == 0 && i + 1 < argc) {
                section = argv_str(argv, ++i);
            } else if (strcmp(argv[i], "--offset") == 0 && i + 1 < argc) {
                if (parse_u64(argv[++i], &off) != 0) {
                    fprintf(stderr, "%s: invalid --offset value\n", CELF_PROGRAM);
                    return 2;
                }
            } else if (strcmp(argv[i], "--length") == 0 && i + 1 < argc) {
                if (parse_u64(argv[++i], &length) != 0) {
                    fprintf(stderr, "%s: invalid --length value\n", CELF_PROGRAM);
                    return 2;
                }
                has_length = 1;
            } else if (strcmp(argv[i], "--raw") == 0) {
                raw = 1;
            } else {
                fprintf(stderr, "%s: unknown option '%s' for dump\n", CELF_PROGRAM, argv[i]);
                return 2;
            }
        }
        return cmd_dump(argv[2], section, off, length, has_length, raw);
    }
    if (strcmp(cmd, "lookup") == 0) {
        if (argc < 4) {
            fprintf(stderr, "%s: lookup needs FILE and SYMBOL\n", CELF_PROGRAM);
            return 2;
        }
        return cmd_lookup(argv[2], argv[3]);
    }
    fprintf(stderr, "%s: unknown command '%s' (try --help)\n", CELF_PROGRAM, cmd);
    return 2;
}
