/* cwireshark — network packet analyzer in Modern C+.
 *
 * Reads pcap / pcapng capture files or captures live traffic (BPF on macOS,
 * AF_PACKET on Linux), dissects Ethernet / IPv4 / IPv6 / TCP / UDP / ICMP /
 * ICMPv6 / ARP / DNS / HTTP / TLS, applies Wireshark-style display filters and
 * renders packet lists, detail trees, hex dumps, JSON / field exports,
 * statistics, TCP stream follow and an interactive three-pane TUI.
 */
#include <cplus/cplus.h>
#include "common.hp"
#include "pcap.hp"
#include "dissect.hp"
#include "filter.hp"
#include "store.hp"
#include "follow.hp"
#include "analyze.hp"
#include "capture.hp"
#include "tui.hp"
#include "selftest.hp"

#include <time.h>

class Options {
    const char *read_file;
    const char *iface;
    const char *write_file;
    const char *filter;
    const char *format;
    const char *follow_format;
    const char *fields[32];
    int nfields;
    const char *stats[16];
    int nstats;
    char sep;
    int header;
    int header_set;
    long count;
    int have_count;
    long duration;
    int have_duration;
    uint32_t snaplen;
    int promisc;
    long detail_frame;
    long hex_frame;
    long follow_stream;
    int have_follow;
    int streams;
    int tui;
    long tui_frame;
    int list_fields;
    int selftest;
    int no_color;
    int quiet;
    int list_interfaces;

    void init(void) {
        this->read_file = (const char *)0;
        this->iface = (const char *)0;
        this->write_file = (const char *)0;
        this->filter = (const char *)0;
        this->format = "table";
        this->follow_format = (const char *)0;
        this->nfields = 0;
        this->nstats = 0;
        this->sep = '\t';
        this->header = -1;
        this->header_set = 0;
        this->count = 0;
        this->have_count = 0;
        this->duration = 0;
        this->have_duration = 0;
        this->snaplen = 262144;
        this->promisc = 0;
        this->detail_frame = -1;
        this->hex_frame = -1;
        this->follow_stream = -1;
        this->have_follow = 0;
        this->streams = 0;
        this->tui = 0;
        this->tui_frame = -1;
        this->list_fields = 0;
        this->selftest = 0;
        this->no_color = 0;
        this->quiet = 0;
        this->list_interfaces = 0;
    }

    Options(void) {
        this->init();
    }
};

static void cw_json_string(FILE *out, const char *s) {
    CWStr tmp = CWStr();
    tmp.json(s);
    fputs(tmp.cstr(), out);
}

class Cli {
    void print_usage(void) {

    printf(
        CW_NAME " %s — network packet analyzer in C+\n"
        "\n"
        "Usage:\n"
        "  cwireshark -r <file.pcap> [options]       analyze a pcap or pcapng capture file\n"
        "  cwireshark -i <interface> [options]       capture live traffic and analyze it\n"
        "  cwireshark -r <file> --tui                open the interactive three-pane TUI\n"
        "  cwireshark --selftest                     run the built-in self tests\n"
        "\n"
        "Capture:\n"
        "  -i <iface>             live capture (macOS BPF devices, Linux AF_PACKET)\n"
        "  -D, --list-interfaces  list capture interfaces\n"
        "  -c <count>             stop after <count> packets\n"
        "  -a <seconds>           stop after <seconds> seconds (live capture)\n"
        "  -s <snaplen>           snapshot length in bytes (default 262144)\n"
        "  -P                     promiscuous mode\n"
        "\n"
        "Input / output:\n"
        "  -r <file>              read a pcap / pcapng file\n"
        "  -w <file>              write packets to a pcap file (with -Y: only matches)\n"
        "  -Y <expr>              display filter (see 'Display filters' below)\n"
        "  -T <format>            output format: table (default), detail, hex, json,\n"
        "                         fields, csv\n"
        "  -e <field>             field to print with -T fields (repeatable)\n"
        "  -E key=value           fields/csv options: separator=<char>, header=y|n\n"
        "  -x <frame>             print the protocol detail tree for one frame\n"
        "  --hex <frame>          print the hex + ASCII dump for one frame\n"
        "  -q, --no-header        omit the table header row\n"
        "  --no-color             disable ANSI colours\n"
        "\n"
        "Analysis:\n"
        "  --tui [frame]          interactive TUI (optional first frame to select)\n"
        "  --follow <stream>      follow TCP stream <n> (see --streams)\n"
        "  --follow-format <fmt>  ascii (default) or hex\n"
        "  --streams              list TCP streams\n"
        "  -z <module>            statistics: summary, hierarchy, conv, endpoints, io\n"
        "                         (repeatable)\n"
        "  -L, --list-fields      list display-filter fields\n"
        "\n"
        "Other:\n"
        "  -h, --help             show this help\n"
        "  -V, --version          show the version\n"
        "  --selftest             run built-in unit tests (dissectors, filters, streams)\n"
        "\n"
        "Display filters (Wireshark-compatible subset):\n"
        "  protocol               tcp, udp, ip, ipv6, arp, icmp, icmpv6, dns, http, tls,\n"
        "                         vlan, eth, data\n"
        "  address / port         host 10.0.0.1   src host 10.0.0.2   port 443   dst port 53\n"
        "  fields                 tcp.port == 80   http.host contains \"example\"   ip.ttl < 64\n"
        "  booleans               and &&  or ||  not !  (parentheses)\n"
        "  field list             cwireshark -L\n",
        CW_VERSION);

    }

    void print_fields(void) {
        int i;
        int n = cw_field_count();
        printf("%-38s %-4s %s\n", "Field", "Type", "Description");
        for (i = 0; i < n; i++) {
            FieldDef fd = cw_field_at(i);
            printf("%-38s %-4s %s\n", fd.name, fd.type, fd.desc);
        }
        printf("%-38s %-4s %s\n", "port", "num", "Shorthand: tcp.port or udp.port");
        printf("%-38s %-4s %s\n", "src port / dst port", "num", "Shorthand: source or destination transport port");
        printf("%-38s %-4s %s\n", "host", "str", "Shorthand: ip.addr, ipv6.addr or ARP protocol addresses");
        printf("%-38s %-4s %s\n", "src host / dst host", "str", "Shorthand: source or destination address");
    }

    int parse_positive(const char *s, long *out) {
        CPLUS_NULLABLE char *end = NULL;
        long v;
        if (s == (const char *)0 || *s == '\0')
            return 0;
        v = strtol(s, &end, 10);
        if (end == (char *)0 || end == s || *end != '\0' || v < 0)
            return 0;
        *out = v;
        return 1;
    }

    void fmt_endpoint(const PacketRec *rec, int src, char *out, size_t n) {

    const Dissect *d = &rec->d;
    out[0] = '\0';
    if (d->has_arp) {
        if (src)
            cw_fmt_ip4(out, n, d->arp_spa);
        else
            cw_fmt_ip4(out, n, d->arp_tpa);
        return;
    }
    if (d->has_ip) {
        if (d->ip_is_v6)
            cw_fmt_ip6(out, n, src ? d->ip_src : d->ip_dst);
        else
            cw_fmt_ip4(out, n, src ? d->ip_src : d->ip_dst);
        return;
    }
    if (d->has_eth) {
        cw_fmt_mac(out, n, src ? d->eth_src : d->eth_dst);
        return;
    }
    snprintf(out, n, "-");

    }

    void print_table(const PacketList *pl, const int *vis, int nvis, int color, int header) {

    int i;
    uint64_t first_ns = 0;
    if (header)
        printf("%7s  %-14s  %-21s  %-21s  %-8s  %6s  %s\n", "No.", "Time", "Source", "Destination", "Protocol", "Length", "Info");
    if (nvis > 0)
        { PacketRec first = pl->item(vis[0]); first_ns = first.ns(); }
    for (i = 0; i < nvis; i++) {
        PacketRec recv = pl->item(vis[i]);
        const PacketRec *rec = &recv;
        const Dissect *d = &rec->d;
        char src[64], dst[64], line[1400];
        double rel = 0.0;
        uint64_t ns = rec->ns();
        this->fmt_endpoint(rec, 1, src, sizeof(src));
        this->fmt_endpoint(rec, 0, dst, sizeof(dst));
        if (ns >= first_ns)
            rel = (double)(ns - first_ns) / 1e9;
        snprintf(line, sizeof(line), "%7u  %-14.6f  %-21s  %-21s  %-8s  %6u  %s", rec->fm.number, rel, src, dst,
                 d->protocol_col, (unsigned)rec->fm.wirelen, d->info);
        if (color) {
            const char *c = tui_color_code(d->color_class);
            if (c[0] != '\0')
                printf("%s%s" CW_RESET "\n", c, line);
            else
                printf("%s\n", line);
        } else {
            printf("%s\n", line);
        }
    }

    }



    void json_string(FILE *out, const char *s) {
        cw_json_string(out, s);
    }

    void print_packet_json(FILE *out, const PacketRec *rec) {

    const Dissect *d = &rec->d;
    char a[80], b[80], tbuf[48];
    int i;
    fprintf(out, "{\"frame\":{\"number\":%u,\"time_epoch\":\"%llu.%09u\",\"time\":", rec->fm.number,
            (unsigned long long)rec->fm.ts_sec, rec->fm.ts_nsec);
    cw_fmt_time(tbuf, sizeof(tbuf), rec->fm.ts_sec, rec->fm.ts_nsec);
    this->json_string(out, tbuf);
    fprintf(out, ",\"cap_len\":%u,\"len\":%u,\"link_type\":\"%s\",\"protocols\":[", rec->fm.caplen, rec->fm.wirelen,
            cw_linktype_name(rec->fm.linktype));
    for (i = 0; i < d->nprotos; i++) {
        if (i > 0)
            fputc(',', out);
        this->json_string(out, d->protos[i]);
    }
    fprintf(out, "]},\"protocol\":");
    this->json_string(out, d->protocol_col);
    this->fmt_endpoint(rec, 1, a, sizeof(a));
    this->fmt_endpoint(rec, 0, b, sizeof(b));
    fprintf(out, ",\"src\":");
    this->json_string(out, a);
    fprintf(out, ",\"dst\":");
    this->json_string(out, b);
    fprintf(out, ",\"length\":%u,\"info\":", (unsigned)rec->fm.wirelen);
    this->json_string(out, d->info);
    if (d->has_eth) {
        cw_fmt_mac(a, sizeof(a), d->eth_src);
        cw_fmt_mac(b, sizeof(b), d->eth_dst);
        fprintf(out, ",\"eth\":{\"src\":");
        this->json_string(out, a);
        fprintf(out, ",\"dst\":");
        this->json_string(out, b);
        fprintf(out, ",\"type\":\"0x%04x\"}", (unsigned)d->eth_type);
    }
    if (d->has_vlan) {
        fprintf(out, ",\"vlan\":{\"id\":%u,\"pcp\":%u}", (unsigned)d->vlan_id[0], (unsigned)d->vlan_pcp[0]);
    }
    if (d->has_arp) {
        cw_fmt_mac(a, sizeof(a), d->arp_sha);
        cw_fmt_mac(b, sizeof(b), d->arp_tha);
        fprintf(out, ",\"arp\":{\"opcode\":%u,\"src_mac\":", (unsigned)d->arp_op);
        this->json_string(out, a);
        fprintf(out, ",\"src_ip\":");
        cw_fmt_ip4(tbuf, sizeof(tbuf), d->arp_spa);
        this->json_string(out, tbuf);
        fprintf(out, ",\"dst_mac\":");
        this->json_string(out, b);
        fprintf(out, ",\"dst_ip\":");
        cw_fmt_ip4(tbuf, sizeof(tbuf), d->arp_tpa);
        this->json_string(out, tbuf);
        fprintf(out, "}");
    }
    if (d->has_ip) {
        if (d->ip_is_v6) {
            cw_fmt_ip6(a, sizeof(a), d->ip_src);
            cw_fmt_ip6(b, sizeof(b), d->ip_dst);
            fprintf(out, ",\"ipv6\":{\"src\":");
            this->json_string(out, a);
            fprintf(out, ",\"dst\":");
            this->json_string(out, b);
            fprintf(out, ",\"next_header\":%u,\"hlim\":%u,\"payload_len\":%u,\"flow\":%u,\"fragment\":%s}", (unsigned)d->ip_proto,
                    (unsigned)d->ip_ttl, (unsigned)(d->ip_total_len >= 40 ? d->ip_total_len - 40 : 0), (unsigned)d->ip_flow,
                    d->ip_is_fragment ? "true" : "false");
        } else {
            cw_fmt_ip4(a, sizeof(a), d->ip_src);
            cw_fmt_ip4(b, sizeof(b), d->ip_dst);
            fprintf(out, ",\"ip\":{\"src\":");
            this->json_string(out, a);
            fprintf(out, ",\"dst\":");
            this->json_string(out, b);
            fprintf(out, ",\"version\":%u,\"hdr_len\":%u,\"len\":%u,\"id\":%u,\"ttl\":%u,\"proto\":%u,\"checksum\":%u,\"checksum_status\":%d,\"flags\":%u,\"frag_offset\":%u,\"fragment\":%s}",
                    (unsigned)d->ip_version, (unsigned)d->ip_hdr_len, (unsigned)d->ip_total_len, (unsigned)d->ip_id,
                    (unsigned)d->ip_ttl, (unsigned)d->ip_proto, (unsigned)d->ip_checksum, d->ip_checksum_status,
                    (unsigned)d->ip_flags, (unsigned)d->ip_frag_off, d->ip_is_fragment ? "true" : "false");
        }
    }
    if (d->has_tcp) {
        fprintf(out,
                ",\"tcp\":{\"src_port\":%u,\"dst_port\":%u,\"seq\":%u,\"ack\":%u,\"hdr_len\":%u,\"flags\":%u,\"syn\":%s,\"ack_flag\":%s,\"fin\":%s,\"rst\":%s,\"psh\":%s,\"window\":%u,\"checksum\":%u,\"payload_len\":%u",
                (unsigned)d->tcp_sport, (unsigned)d->tcp_dport, (unsigned)d->tcp_seq, (unsigned)d->tcp_ack,
                (unsigned)d->tcp_hdr_len, (unsigned)d->tcp_flags, (d->tcp_flags & 0x002u) ? "true" : "false",
                (d->tcp_flags & 0x010u) ? "true" : "false", (d->tcp_flags & 0x001u) ? "true" : "false",
                (d->tcp_flags & 0x004u) ? "true" : "false", (d->tcp_flags & 0x008u) ? "true" : "false",
                (unsigned)d->tcp_window, (unsigned)d->tcp_checksum, (unsigned)d->l4_payload_len);
        if (d->tcp_has_mss)
            fprintf(out, ",\"mss\":%u", (unsigned)d->tcp_mss);
        if (d->tcp_has_ws)
            fprintf(out, ",\"window_scale\":%d", d->tcp_ws);
        fprintf(out, "}");
    }
    if (d->has_udp) {
        fprintf(out, ",\"udp\":{\"src_port\":%u,\"dst_port\":%u,\"length\":%u,\"checksum\":%u,\"payload_len\":%u}",
                (unsigned)d->udp_sport, (unsigned)d->udp_dport, (unsigned)d->udp_length, (unsigned)d->udp_checksum,
                (unsigned)d->l4_payload_len);
    }
    if (d->has_icmp || d->has_icmp6) {
        fprintf(out, ",\"%s\":{\"type\":%u,\"code\":%u", d->has_icmp6 ? "icmpv6" : "icmp", (unsigned)d->icmp_type, (unsigned)d->icmp_code);
        if (d->icmp_has_id)
            fprintf(out, ",\"ident\":%u,\"seq\":%u", (unsigned)d->icmp_id, (unsigned)d->icmp_seq);
        fprintf(out, "}");
    }
    if (d->has_dns) {
        fprintf(out, ",\"dns\":{\"id\":%u,\"response\":%s,\"opcode\":%u,\"rcode\":%u,\"qname\":", (unsigned)d->dns_id,
                d->dns_is_response ? "true" : "false", (unsigned)d->dns_opcode, (unsigned)d->dns_rcode);
        this->json_string(out, d->dns_qname);
        fprintf(out, ",\"qtype\":%u,\"answers\":[", (unsigned)d->dns_qtype);
        for (i = 0; i < d->dns_answer_count; i++) {
            if (i > 0)
                fputc(',', out);
            this->json_string(out, d->dns_answers[i]);
        }
        fprintf(out, "]}");
    }
    if (d->has_http) {
        fprintf(out, ",\"http\":{\"request\":%s", d->http_is_request ? "true" : "false");
        if (d->http_is_request) {
            fprintf(out, ",\"method\":");
            this->json_string(out, d->http_method);
            fprintf(out, ",\"uri\":");
            this->json_string(out, d->http_uri);
        } else {
            fprintf(out, ",\"status\":%d,\"phrase\":", d->http_status);
            this->json_string(out, d->http_reason);
        }
        fprintf(out, ",\"version\":");
        this->json_string(out, d->http_version);
        if (d->http_host[0] != '\0') {
            fprintf(out, ",\"host\":");
            this->json_string(out, d->http_host);
        }
        if (d->http_user_agent[0] != '\0') {
            fprintf(out, ",\"user_agent\":");
            this->json_string(out, d->http_user_agent);
        }
        if (d->http_server[0] != '\0') {
            fprintf(out, ",\"server\":");
            this->json_string(out, d->http_server);
        }
        if (d->http_content_type[0] != '\0') {
            fprintf(out, ",\"content_type\":");
            this->json_string(out, d->http_content_type);
        }
        if (d->http_has_length)
            fprintf(out, ",\"content_length\":%llu", (unsigned long long)d->http_content_length);
        fprintf(out, "}");
    }
    if (d->has_tls) {
        fprintf(out, ",\"tls\":{\"content_type\":%u,\"version\":%u,\"length\":%u", (unsigned)d->tls_content_type,
                (unsigned)d->tls_version, (unsigned)d->tls_length);
        if (d->tls_content_type == 22) {
            fprintf(out, ",\"handshake_type\":%d", d->tls_handshake_type);
            if (d->tls_sni[0] != '\0') {
                fprintf(out, ",\"sni\":");
                this->json_string(out, d->tls_sni);
            }
            if (d->tls_alpn[0] != '\0') {
                fprintf(out, ",\"alpn\":");
                this->json_string(out, d->tls_alpn);
            }
        }
        if (d->tls_content_type == 21)
            fprintf(out, ",\"alert\":{\"level\":%d,\"description\":%d}", d->tls_alert_level, d->tls_alert_desc);
        fprintf(out, "}");
    }
    fprintf(out, "}");

    }


    void write_filtered_pcap(const Options *opt, const PacketList *pl, const int *vis, int nvis) {

    char err[256];
    PcapWriter w = PcapWriter();
    w.open(opt->write_file, pl->linktype, pl->nano, err, sizeof(err));
    int i;
    if (w.failed || w.fp == (FILE *)0) {
        fprintf(stderr, CW_NAME ": %s\n", err);
        exit(1);
    }
    for (i = 0; i < nvis; i++) {
        PacketRec rec = pl->item(vis[i]);
        const PacketRec *rp = &rec;
        PcapPacket pkt = PcapPacket();
        pkt.ts_sec = rp->fm.ts_sec;
        pkt.ts_nsec = rp->fm.ts_nsec;
        pkt.caplen = rp->fm.caplen;
        pkt.origlen = rp->fm.wirelen;
        pkt.data = rp->data;
        w.write(&pkt);
    }
    if (w.failed)
        fprintf(stderr, CW_NAME ": error writing '%s'\n", opt->write_file);
    w.drop();

    }


};

static void print_detail_packet(const PacketRec *rec) {

    PacketTree t = PacketTree();
    int i;
    t.build(&rec->fm, &rec->d);
    for (i = 0; i < t.count; i++) {
        int k;
        for (k = 0; k < t.lines[i].depth * 4; k++)
            putchar(' ');
        printf("%s\n", t.lines[i].text);
    }

    }

static void print_hex_packet(const PacketRec *rec, int with_header) {

    CWStr s = CWStr();
    
    if (with_header)
        s.printf("Frame %u: %u bytes captured of %u bytes on wire\n", rec->fm.number, rec->fm.caplen, rec->fm.wirelen);
    s.hexdump(rec->data, rec->caplen, rec->caplen);
    fputs(s.cstr(), stdout);
    

    }

static void print_fields_packet(const PacketList *pl_unused, const PacketRec *rec, const Options *opt, const Filter *filter) {

    int i;
    (void)pl_unused;
    for (i = 0; i < opt->nfields; i++) {
        FVal vals[4];
        int n = filter->field_get_list(&rec->fm, &rec->d, opt->fields[i], vals, 4);
        if (i > 0)
            putchar(opt->sep);
        if (n > 0) {
            int k;
            for (k = 0; k < n; k++) {
                if (k > 0)
                    putchar(',');
                if (vals[k].type == FV_NUM)
                    printf("%lld", (long long)vals[k].num);
                else
                    fputs(vals[k].str, stdout);
            }
        }
    }
    putchar('\n');

    }

static int load_file(const char *path, PacketList *pl, char *err, size_t errlen) {

    PcapReader r = PcapReader();
    r.open(path);
    PcapPacket pkt = PcapPacket();
    int rc;
    if (r.fp == (FILE *)0) {
        if (r.error[0] != '\0')
            snprintf(err, errlen, "%s", r.error);
        else
            snprintf(err, errlen, "cannot open '%s'", path);
        
        return -1;
    }
    pl->init(r.linktype, r.nano);
    for (;;) {
        memset(&pkt, 0, sizeof(pkt));
        rc = r.next(&pkt);
        if (rc == 0)
            break;
        if (rc < 0) {
            snprintf(err, errlen, "%s", r.error);
            
            return -1;
        }
        pl->push_owned(&pkt, r.linktype);
    }
    
    return 0;

    }

static int run_capture_cli(const Options *opt, PacketList *pl, Filter *filter, int **out_vis, int *out_nvis) {

    Capture cap = Capture();
    cap.open(opt->iface, opt->promisc, opt->snaplen);
    PcapWriter w = PcapWriter();
    char werr[256];
    int have_writer = 0;
    struct timespec start;
    uint64_t first_ns = 0;
    uint64_t first_display_ns = 0;
    int shown = 0;
    if (cap.fd < 0) {
        fprintf(stderr, CW_NAME ": %s\n", cap.error);
        
        return 1;
    }
    pl->init(cap.linktype, 0);
    if (opt->write_file != (const char *)0) {
        w.open(opt->write_file, cap.linktype, 0, werr, sizeof(werr));
        if (w.failed) {
            fprintf(stderr, CW_NAME ": %s\n", werr);
            
            return 1;
        }
        have_writer = 1;
    }
    if (opt->format == (const char *)0 && opt->nstats == 0 && !opt->tui && !opt->streams && !opt->have_follow) {
        if (!opt->quiet)
            printf("%7s  %-14s  %-21s  %-21s  %-8s  %6s  %s\n", "No.", "Time", "Source", "Destination", "Protocol", "Length", "Info");
        fflush(stdout);
    }
    clock_gettime(CLOCK_MONOTONIC, &start);
    for (;;) {
        PcapPacket pkt = PcapPacket();
        int rc;
        uint64_t ns;
        if (opt->have_count && (long)pl->count() >= opt->count)
            break;
        if (opt->have_duration) {
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            if (now.tv_sec - start.tv_sec >= opt->duration)
                break;
        }
        memset(&pkt, 0, sizeof(pkt));
        rc = cap.next(&pkt, 200);
        if (rc == 0)
            continue;
        if (rc < 0) {
            if (cap.error[0] != '\0')
                fprintf(stderr, CW_NAME ": capture error: %s\n", cap.error);
            break;
        }
        if (have_writer) {
            if (w.write(&pkt) < 0)
                fprintf(stderr, CW_NAME ": error writing '%s'\n", opt->write_file);
        }
        pl->push_owned(&pkt, cap.linktype);
        {
            PacketRec rec = pl->item(pl->count() - 1);
            if (filter->ok() && filter->matches(&rec.fm, &rec.d)) {
                if (opt->format == (const char *)0 && !opt->tui) {
                    int idx = (int)(pl->count() - 1);
                    int one = idx;
                    ns = rec.ns();
                    if (shown == 0)
                        first_display_ns = ns;
                    Cli cli2 = Cli();
                    cli2.print_table(pl, &one, 1, !opt->no_color && isatty(STDOUT_FILENO), 0);
                    (void)first_ns;
                    fflush(stdout);
                    shown++;
                }
            }
        }
    }
    if (have_writer)
        w.drop();
    *out_vis = pl->visible(filter, out_nvis);
    return 0;
    }

/* ---------------- main ---------------- */

int main(int argc, char **argv) {
    Cli cli = Cli();
    Options opt = Options();
    opt.init();
    PacketList pl = PacketList();
    Filter filter = Filter();
    int i;
    CPLUS_NULLABLE int *vis = NULL;
    int nvis = 0;
    const char *source = "";
    int rc = 0;

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) { cli.print_usage(); return 0; }
        else if (strcmp(a, "-V") == 0 || strcmp(a, "--version") == 0) { printf(CW_NAME " %s\n", CW_VERSION); return 0; }
        else if (strcmp(a, "--selftest") == 0) { opt.selftest = 1; }
        else if (strcmp(a, "-L") == 0 || strcmp(a, "--list-fields") == 0) { opt.list_fields = 1; }
        else if (strcmp(a, "-D") == 0 || strcmp(a, "--list-interfaces") == 0) { opt.list_interfaces = 1; }
        else if (strcmp(a, "-i") == 0 && i + 1 < argc) { opt.iface = argv[++i]; }
        else if (strcmp(a, "-r") == 0 && i + 1 < argc) { opt.read_file = argv[++i]; }
        else if (strcmp(a, "-w") == 0 && i + 1 < argc) { opt.write_file = argv[++i]; }
        else if (strcmp(a, "-Y") == 0 && i + 1 < argc) { opt.filter = argv[++i]; }
        else if (strcmp(a, "-T") == 0 && i + 1 < argc) { opt.format = argv[++i]; }
        else if (strcmp(a, "-e") == 0 && i + 1 < argc) {
            if (opt.nfields >= 32) { fprintf(stderr, CW_NAME ": too many -e fields (max 32)\n"); return 2; }
            opt.fields[opt.nfields++] = argv[++i];
        }
        else if (strcmp(a, "-E") == 0 && i + 1 < argc) {
            const char *kv = argv[++i];
            if (strncmp(kv, "separator=", 10) == 0 && kv[10] != '\0')
                opt.sep = kv[10];
            else if (strncmp(kv, "header=", 7) == 0) {
                opt.header = kv[7] == 'y' || kv[7] == 'Y' ? 1 : 0;
                opt.header_set = 1;
            } else {
                fprintf(stderr, CW_NAME ": unknown -E option '%s' (supported: separator=<char>, header=y|n)\n", kv);
                return 2;
            }
        }
        else if (strcmp(a, "-c") == 0 && i + 1 < argc) {
            if (!cli.parse_positive(argv[++i], &opt.count)) { fprintf(stderr, CW_NAME ": invalid -c value\n"); return 2; }
            opt.have_count = 1;
        }
        else if (strcmp(a, "-a") == 0 && i + 1 < argc) {
            if (!cli.parse_positive(argv[++i], &opt.duration)) { fprintf(stderr, CW_NAME ": invalid -a value\n"); return 2; }
            opt.have_duration = 1;
        }
        else if (strcmp(a, "-s") == 0 && i + 1 < argc) {
            long v = 0;
            if (!cli.parse_positive(argv[++i], &v)) { fprintf(stderr, CW_NAME ": invalid -s value\n"); return 2; }
            opt.snaplen = (uint32_t)v;
        }
        else if (strcmp(a, "-P") == 0) { opt.promisc = 1; }
        else if (strcmp(a, "-x") == 0 && i + 1 < argc) {
            if (!cli.parse_positive(argv[++i], &opt.detail_frame)) { fprintf(stderr, CW_NAME ": invalid -x value\n"); return 2; }
        }
        else if (strcmp(a, "--hex") == 0 && i + 1 < argc) {
            if (!cli.parse_positive(argv[++i], &opt.hex_frame)) { fprintf(stderr, CW_NAME ": invalid --hex value\n"); return 2; }
        }
        else if (strcmp(a, "--follow") == 0 && i + 1 < argc) {
            if (!cli.parse_positive(argv[++i], &opt.follow_stream)) { fprintf(stderr, CW_NAME ": invalid --follow value\n"); return 2; }
            opt.have_follow = 1;
        }
        else if (strcmp(a, "--follow-format") == 0 && i + 1 < argc) { opt.follow_format = argv[++i]; }
        else if (strcmp(a, "--streams") == 0) { opt.streams = 1; }
        else if (strcmp(a, "--tui") == 0) {
            opt.tui = 1;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                long v = 0;
                if (cli.parse_positive(argv[i + 1], &v)) {
                    opt.tui_frame = v;
                    i++;
                }
            }
        }
        else if (strcmp(a, "-z") == 0 && i + 1 < argc) {
            if (opt.nstats >= 16) { fprintf(stderr, CW_NAME ": too many -z modules (max 16)\n"); return 2; }
            opt.stats[opt.nstats++] = argv[++i];
        }
        else if (strcmp(a, "-q") == 0 || strcmp(a, "--no-header") == 0) { opt.quiet = 1; }
        else if (strcmp(a, "--no-color") == 0) { opt.no_color = 1; }
        else if (strcmp(a, "--color") == 0) { opt.no_color = 0; }
        else {
            fprintf(stderr, CW_NAME ": unknown option '%s' (try --help)\n", a);
            return 2;
        }
    }

    if (opt.list_fields) { cli.print_fields(); return 0; }
    if (opt.selftest) return cw_selftest_run();
    if (opt.list_interfaces) {
        CWStr s = CWStr();
        Capture caplist = Capture();
        caplist.list_interfaces(&s);
        fputs(s.cstr(), stdout);
        return 0;
    }
    if (opt.format != (const char *)0 && strcmp(opt.format, "fields") != 0 && strcmp(opt.format, "table") != 0 &&
        strcmp(opt.format, "detail") != 0 && strcmp(opt.format, "hex") != 0 && strcmp(opt.format, "json") != 0 &&
        strcmp(opt.format, "csv") != 0) {
        fprintf(stderr, CW_NAME ": unknown output format '%s' (table, detail, hex, json, fields, csv)\n", opt.format);
        return 2;
    }
    if (strcmp(opt.format, "fields") == 0 && opt.nfields == 0) {
        fprintf(stderr, CW_NAME ": -T fields requires at least one -e <field>\n");
        return 2;
    }
    if (opt.read_file == (const char *)0 && opt.iface == (const char *)0) {
        fprintf(stderr, CW_NAME ": nothing to do: pass -r <file> or -i <interface> (try --help)\n");
        return 2;
    }
    if (opt.read_file != (const char *)0 && opt.iface != (const char *)0) {
        fprintf(stderr, CW_NAME ": pass either -r <file> or -i <interface>, not both\n");
        return 2;
    }
    if (opt.iface != (const char *)0 && (opt.write_file != (const char *)0) && opt.tui) {
        fprintf(stderr, CW_NAME ": -w is not supported together with --tui\n");
        return 2;
    }
    if (opt.follow_format != (const char *)0 && strcmp(opt.follow_format, "ascii") != 0 && strcmp(opt.follow_format, "hex") != 0) {
        fprintf(stderr, CW_NAME ": --follow-format must be 'ascii' or 'hex'\n");
        return 2;
    }
    if (opt.nfields > 0) {
        int k;
        for (k = 0; k < opt.nfields; k++) {
            if (!cw_field_known(opt.fields[k])) {
                fprintf(stderr, CW_NAME ": unknown field '%s' (see -L)\n", opt.fields[k]);
                return 2;
            }
        }
    }

    if (!filter.compile(opt.filter == (const char *)0 ? "" : opt.filter)) {
        fprintf(stderr, CW_NAME ": invalid filter: %s\n", filter.error());
        return 2;
    }

    /* ---- TUI with live capture ---- */
    if (opt.tui && opt.iface != (const char *)0) {
        Capture cap = Capture();
        char label[256];
        int trc;
        cap.open(opt.iface, opt.promisc, opt.snaplen);
        if (cap.fd < 0) {
            fprintf(stderr, CW_NAME ": %s\n", cap.error);
            return 1;
        }
        pl.init(cap.linktype, 0);
        snprintf(label, sizeof(label), "%s (live)", opt.iface);
        {
            TuiState tui = TuiState();
            trc = tui.run(&pl, label, opt.filter, &cap, opt.have_count ? (uint32_t)opt.count : 0, (int)opt.tui_frame);
        }
        pl.drop();
        return trc;
    }

    /* ---- load ---- */
    if (opt.read_file != (const char *)0) {
        char err[256];
        err[0] = '\0';
        if (load_file(opt.read_file, &pl, err, sizeof(err)) != 0) {
            fprintf(stderr, CW_NAME ": %s\n", err);
            pl.drop();
            return 1;
        }
        source = opt.read_file;
        vis = pl.visible(&filter, &nvis);
    } else {
        int crc = run_capture_cli(&opt, &pl, &filter, &vis, &nvis);
        if (crc != 0) {
            pl.drop();
            return crc;
        }
        source = opt.iface;
    }
    if (vis == NULL) {
        fprintf(stderr, CW_NAME ": out of memory\n");
        pl.drop();
        return 1;
    }

    /* ---- write filtered pcap ---- */
    if (opt.write_file != (const char *)0 && opt.iface == (const char *)0)
        cli.write_filtered_pcap(&opt, &pl, vis, nvis);

    if (opt.tui) {
        int trc;
        {
            TuiState tui = TuiState();
            trc = tui.run(&pl, source, opt.filter, (Capture *)0, 0, (int)opt.tui_frame);
        }
        free(vis);
        pl.drop();
        return trc;
    }

    if (opt.have_follow) {
        TcpStreamPool pool = TcpStreamPool();
        CWStr out = CWStr();
        int n;
        pool.build(&pl, vis, nvis);
        n = pool.count();
        if (opt.follow_stream >= n) {
            fprintf(stderr, CW_NAME ": no TCP stream %ld (capture has %d streams; try --streams)\n", opt.follow_stream, n);
            pool.drop();
            free(vis);
            pl.drop();
            return 1;
        }
        {
            TcpStream stm = pool.at((int)opt.follow_stream);
            stm.render((int)opt.follow_stream,
                       opt.follow_format != (const char *)0 && strcmp(opt.follow_format, "hex") == 0, &out);
        }
        if (!opt.no_color && isatty(STDOUT_FILENO)) {
            /* colour the direction headers only in text mode */
        }
        fputs(out.cstr(), stdout);
        pool.drop();
        free(vis);
        pl.drop();
        return 0;
    }
    if (opt.streams) {
        TcpStreamPool pool = TcpStreamPool();
        CWStr out = CWStr();
        pool.build(&pl, vis, nvis);
        pool.render(&out);
        fputs(out.cstr(), stdout);
        pool.drop();
        free(vis);
        pl.drop();
        return 0;
    }
    if (opt.nstats > 0) {
        int k;
        for (k = 0; k < opt.nstats; k++) {
            CWStr out = CWStr();
            Analyzer an = Analyzer();
            an.render(&pl, vis, nvis, opt.stats[k], source, &out);
            fputs(out.cstr(), stdout);
            if (k + 1 < opt.nstats)
                putchar('\n');
        }
        free(vis);
        pl.drop();
        return 0;
    }
    if (opt.detail_frame >= 0 || opt.hex_frame >= 0) {
        long want = opt.detail_frame >= 0 ? opt.detail_frame : opt.hex_frame;
        uint32_t want32 = (uint32_t)want;
        PacketRec found = PacketRec();
        if (!pl.find_frame(want32, &found)) {
            fprintf(stderr, CW_NAME ": frame %ld does not exist (capture has %d frames)\n", want, pl.count());
            free(vis);
            pl.drop();
            return 1;
        }
        if (opt.detail_frame >= 0)
            print_detail_packet(&found);
        if (opt.hex_frame >= 0)
            print_hex_packet(&found, 0);
        free(vis);
        pl.drop();
        return 0;
    }

    if (strcmp(opt.format, "table") == 0) {
        int color = !opt.no_color && isatty(STDOUT_FILENO);
        cli.print_table(&pl, vis, nvis, color, !opt.quiet);
    } else if (strcmp(opt.format, "detail") == 0) {
        for (i = 0; i < nvis; i++) {
            PacketRec rec = pl.item(vis[i]);
            print_detail_packet(&rec);
            if (i + 1 < nvis)
                putchar('\n');
        }
    } else if (strcmp(opt.format, "hex") == 0) {
        for (i = 0; i < nvis; i++) {
            PacketRec rec = pl.item(vis[i]);
            print_hex_packet(&rec, 1);
            if (i + 1 < nvis)
                putchar('\n');
        }
    } else if (strcmp(opt.format, "json") == 0) {
        printf("[\n");
        for (i = 0; i < nvis; i++) {
            PacketRec rec = pl.item(vis[i]);
            printf("  ");
            cli.print_packet_json(stdout, &rec);
            printf("%s\n", i + 1 < nvis ? "," : "");
        }
        printf("]\n");
    } else if (strcmp(opt.format, "fields") == 0) {
        int hdr = opt.header_set ? opt.header : 0;
        if (hdr) {
            for (i = 0; i < opt.nfields; i++) {
                if (i > 0)
                    putchar(opt.sep);
                fputs(opt.fields[i], stdout);
            }
            putchar('\n');
        }
        for (i = 0; i < nvis; i++) {
            PacketRec rec = pl.item(vis[i]);
            print_fields_packet(&pl, &rec, &opt, &filter);
        }
    } else if (strcmp(opt.format, "csv") == 0) {
        int hdr = opt.header_set ? opt.header : 1;
        Options cop = opt;
        if (cop.sep == '\t')
            cop.sep = ',';
        if (cop.nfields == 0) {
            cop.fields[0] = "frame.number";
            cop.fields[1] = "frame.time_epoch";
            cop.fields[2] = "src";
            cop.fields[3] = "dst";
            cop.fields[4] = "protocol";
            cop.fields[5] = "frame.len";
            cop.fields[6] = "info";
            cop.nfields = 7;
        }
        if (hdr) {
            for (i = 0; i < cop.nfields; i++) {
                if (i > 0)
                    putchar(cop.sep);
                fputs(cop.fields[i], stdout);
            }
            putchar('\n');
        }
        for (i = 0; i < nvis; i++) {
            PacketRec recv = pl.item(vis[i]);
            const PacketRec *rec = &recv;
            const Dissect *d = &rec->d;
            int k;
            for (k = 0; k < cop.nfields; k++) {
                if (k > 0)
                    putchar(cop.sep);
                if (strcmp(cop.fields[k], "src") == 0 || strcmp(cop.fields[k], "dst") == 0) {
                    char e[80];
                    cli.fmt_endpoint(rec, strcmp(cop.fields[k], "src") == 0, e, sizeof(e));
                    fputs(e, stdout);
                } else if (strcmp(cop.fields[k], "protocol") == 0) {
                    fputs(d->protocol_col, stdout);
                } else if (strcmp(cop.fields[k], "info") == 0) {
                    fputs(d->info, stdout);
                } else {
                    FVal vals[4];
                    int n = filter.field_get_list(&rec->fm, &rec->d, cop.fields[k], vals, 4);
                    if (n > 0) {
                        int q;
                        for (q = 0; q < n; q++) {
                            if (q > 0)
                                putchar(',');
                            if (vals[q].type == FV_NUM)
                                printf("%lld", (long long)vals[q].num);
                            else
                                fputs(vals[q].str, stdout);
                        }
                    }
                }
            }
            putchar('\n');
        }
    }

    free(vis);
    pl.drop();
    (void)rc;
    return 0;
}
