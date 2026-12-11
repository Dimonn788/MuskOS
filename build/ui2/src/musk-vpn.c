/* musk-vpn - subscription VPN client for MuskOS.
 *
 * Reads a subscription link (base64 list of vless:// / trojan:// URIs, the
 * format used by Happ, v2rayN and most providers), shows the servers and
 * runs the bundled Xray core.  In TUN mode Xray takes over the default route
 * and DNS, so every program is tunnelled; proxy mode exposes a local
 * SOCKS/HTTP proxy instead (useful without root or without the tun module).
 */
#define _GNU_SOURCE
#include <gtk/gtk.h>

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define CORE       "/usr/libexec/muskos/xray"
#define RUN_DIR    "/run/muskos/vpn"
#define RUN_CONF   RUN_DIR "/config.json"
#define RUN_PID    RUN_DIR "/pid"
#define VPN_LOG    "/var/log/musk-vpn.log"

typedef struct {
    char name[160];
    char proto[16];          /* vless | trojan */
    char host[256];
    int  port;
    char id[160];            /* uuid or password */
    char security[16];       /* reality | tls | none */
    char sni[256];
    char pbk[128];
    char sid[64];
    char fp[32];
    char flow[40];
    char net[16];            /* tcp | ws | grpc */
    char path[256];
    char hosthdr[256];
    char service[64];
} Server;

static Server *servers = NULL;
static int nservers = 0, capservers = 0;
static int selected = -1;

static GtkWidget *window, *list, *search, *sel_name, *sel_sub, *status_lbl,
                 *power_btn, *spinner, *ping_lbl, *mode_switch, *sub_btn,
                 *refresh_btn, *hint_lbl;
static guint ping_timeout = 0;
static int vpn_pid = 0;
static int vpn_gen = 0;
static char sub_url[1024];
static char mode[8] = "tun";
static char hwid[64];
static char happ_ua[64] = "Happ/2.9.0";

/* A "Happ" subscription is not a base64 list: the panel returns a JSON array
 * of complete Xray configurations, one per server.  Keep the raw body and
 * byte ranges into it, so switching servers does not copy half a megabyte. */
typedef struct {
    size_t off, len;
    char name[192];
} JsonItem;
static char *sub_json = NULL;
static JsonItem *jitems = NULL;
static int njitems = 0, capjitems = 0;
static int sub_is_json = 0;

/* --------------------------------------------------------------- utility */

static void clean_display_name(const char *in, char *out, size_t n);

static void json_escape(const char *in, char *out, size_t n)
{
    size_t j = 0;
    for (size_t i = 0; in && in[i] && j + 8 < n; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c == '"' || c == '\\') { out[j++] = '\\'; out[j++] = (char)c; }
        else if (c == '\n') { out[j++] = '\\'; out[j++] = 'n'; }
        else if (c == '\r') { out[j++] = '\\'; out[j++] = 'r'; }
        else if (c == '\t') { out[j++] = '\\'; out[j++] = 't'; }
        else if (c < 0x20) j += (size_t)snprintf(out + j, n - j, "\\u%04x", c);
        else out[j++] = (char)c;
    }
    out[j] = 0;
}

static int b64val(int c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

/* Decode base64 (standard or URL-safe, whitespace ignored). */
static size_t b64decode(const char *in, char **out)
{
    size_t n = strlen(in), j = 0;
    int acc = 0, bits = 0;
    char *buf = g_malloc(n + 4);
    for (size_t i = 0; i < n; i++) {
        int v = b64val((unsigned char)in[i]);
        if (v < 0) continue;
        acc = (acc << 6) | v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            buf[j++] = (char)((acc >> bits) & 0xFF);
        }
    }
    buf[j] = 0;
    *out = buf;
    return j;
}

static void url_decode(const char *in, char *out, size_t n)
{
    size_t j = 0;
    for (size_t i = 0; in[i] && j + 1 < n; i++) {
        if (in[i] == '%' && isxdigit((unsigned char)in[i + 1]) &&
            isxdigit((unsigned char)in[i + 2])) {
            char h[3] = { in[i + 1], in[i + 2], 0 };
            out[j++] = (char)strtol(h, NULL, 16);
            i += 2;
        } else if (in[i] == '+') {
            out[j++] = ' ';
        } else {
            out[j++] = in[i];
        }
    }
    out[j] = 0;
}

static void conf_path(char *out, size_t n, const char *name)
{
    g_snprintf(out, n, "%s/muskos/%s", g_get_user_config_dir(), name);
}

static char *read_text(const char *path)
{
    char *data = NULL;
    if (!g_file_get_contents(path, &data, NULL, NULL))
        return NULL;
    return data;
}

/* ------------------------------------------------------------- subscription */

static void servers_clear(void)
{
    nservers = 0;
    selected = -1;
}

static Server *server_new(void)
{
    if (nservers == capservers) {
        capservers = capservers ? capservers * 2 : 32;
        servers = g_realloc(servers, sizeof(Server) * (size_t)capservers);
    }
    Server *s = &servers[nservers];
    memset(s, 0, sizeof(*s));
    s->port = 443;
    g_strlcpy(s->security, "none", sizeof(s->security));
    g_strlcpy(s->fp, "chrome", sizeof(s->fp));
    g_strlcpy(s->net, "tcp", sizeof(s->net));
    g_strlcpy(s->path, "/", sizeof(s->path));
    nservers++;
    return s;
}

static int parse_uri(const char *uri)
{
    Server *s = server_new();
    const char *p = strstr(uri, "://");
    if (!p) return 0;
    size_t sl = (size_t)(p - uri);
    if (sl >= sizeof(s->proto)) return 0;
    memcpy(s->proto, uri, sl);
    s->proto[sl] = 0;
    p += 3;

    const char *hash = strchr(p, '#');
    const char *qmark = strchr(p, '?');
    const char *auth_end = hash ? hash : p + strlen(p);
    if (qmark && qmark < auth_end) auth_end = qmark;

    const char *at = NULL;
    for (const char *t = p; t < auth_end; t++)
        if (*t == '@') at = t;
    if (!at) return 0;

    char userinfo[256] = "";
    size_t ul = (size_t)(at - p);
    if (ul >= sizeof(userinfo)) ul = sizeof(userinfo) - 1;
    memcpy(userinfo, p, ul);
    userinfo[ul] = 0;
    url_decode(userinfo, s->id, sizeof(s->id));

    const char *hostp = at + 1;
    char hostbuf[300] = "";
    size_t hl = (size_t)(auth_end - hostp);
    if (hl >= sizeof(hostbuf)) hl = sizeof(hostbuf) - 1;
    memcpy(hostbuf, hostp, hl);
    hostbuf[hl] = 0;

    if (hostbuf[0] == '[') {
        char *close = strchr(hostbuf, ']');
        if (close) {
            *close = 0;
            g_strlcpy(s->host, hostbuf + 1, sizeof(s->host));
            if (close[1] == ':') s->port = atoi(close + 2);
        }
    } else {
        char *colon = strrchr(hostbuf, ':');
        if (colon) {
            *colon = 0;
            s->port = atoi(colon + 1);
        }
        g_strlcpy(s->host, hostbuf, sizeof(s->host));
    }
    if (!s->host[0] || s->port <= 0 || s->port > 65535) return 0;

    if (hash && hash[1]) {
        char name[256], clean[256];
        url_decode(hash + 1, name, sizeof(name));
        clean_display_name(name, clean, sizeof(clean));
        g_strlcpy(s->name, clean, sizeof(s->name));
    }
    if (!s->name[0])
        g_snprintf(s->name, sizeof(s->name), "%s:%d", s->host, s->port);

    if (!strcmp(s->proto, "trojan"))
        g_strlcpy(s->security, "tls", sizeof(s->security));

    /* query string (a fragment may follow it) */
    if (qmark) {
        char query[2048];
        size_t ql = hash && hash > qmark ? (size_t)(hash - qmark - 1)
                                        : strlen(qmark + 1);
        if (ql >= sizeof(query)) ql = sizeof(query) - 1;
        memcpy(query, qmark + 1, ql);
        query[ql] = 0;
        char *save = NULL;
        for (char *kv = strtok_r(query, "&", &save); kv;
             kv = strtok_r(NULL, "&", &save)) {
            char *eq = strchr(kv, '=');
            if (!eq) continue;
            *eq = 0;
            char key[64], val[512];
            url_decode(kv, key, sizeof(key));
            url_decode(eq + 1, val, sizeof(val));
            if (!strcmp(key, "security")) g_strlcpy(s->security, val, sizeof(s->security));
            else if (!strcmp(key, "sni")) g_strlcpy(s->sni, val, sizeof(s->sni));
            else if (!strcmp(key, "pbk")) g_strlcpy(s->pbk, val, sizeof(s->pbk));
            else if (!strcmp(key, "sid")) g_strlcpy(s->sid, val, sizeof(s->sid));
            else if (!strcmp(key, "fp")) g_strlcpy(s->fp, val, sizeof(s->fp));
            else if (!strcmp(key, "flow")) g_strlcpy(s->flow, val, sizeof(s->flow));
            else if (!strcmp(key, "type")) g_strlcpy(s->net, val, sizeof(s->net));
            else if (!strcmp(key, "path")) g_strlcpy(s->path, val, sizeof(s->path));
            else if (!strcmp(key, "host")) g_strlcpy(s->hosthdr, val, sizeof(s->hosthdr));
            else if (!strcmp(key, "serviceName")) g_strlcpy(s->service, val, sizeof(s->service));
        }
    }
    if (!s->sni[0]) g_strlcpy(s->sni, s->host, sizeof(s->sni));
    return 1;
}

/* ------------------------------------------------ Happ JSON subscription */

static void json_skip_ws(const char **pp)
{
    const char *p = *pp;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    *pp = p;
}

static const char *json_skip_string(const char *p)
{
    p++;                                   /* opening quote */
    while (*p) {
        if (*p == '\\' && p[1]) p += 2;
        else if (*p == '"') return p + 1;
        else p++;
    }
    return NULL;
}

static const char *json_skip_value(const char *p)
{
    json_skip_ws(&p);
    if (*p == '"')
        return json_skip_string(p);
    if (*p == '{' || *p == '[') {
        int depth = 0;
        while (*p) {
            if (*p == '"') {
                p = json_skip_string(p);
                if (!p) return NULL;
                continue;
            }
            if (*p == '{' || *p == '[') depth++;
            else if (*p == '}' || *p == ']') {
                depth--;
                if (depth == 0) return p + 1;
            }
            p++;
        }
        return NULL;
    }
    while (*p && *p != ',' && *p != ']' && *p != '}') p++;
    return p;
}

static int utf8_decode(const char *p, unsigned *cp)
{
    unsigned char c = (unsigned char)p[0];
    if (c < 0x80) { *cp = c; return 1; }
    if ((c & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
        *cp = ((unsigned)(c & 0x1F) << 6) | (unsigned char)p[1];
        return 2;
    }
    if ((c & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        *cp = ((unsigned)(c & 0x0F) << 12) |
              ((unsigned)(unsigned char)p[1] << 6) | (unsigned char)p[2];
        return 3;
    }
    if ((c & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 &&
        (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
        *cp = ((unsigned)(c & 0x07) << 18) |
              ((unsigned)(unsigned char)p[1] << 12) |
              ((unsigned)(unsigned char)p[2] << 6) | (unsigned char)p[3];
        return 4;
    }
    *cp = 0xFFFD;
    return 1;
}

/* The panel puts country flags in the remarks.  MuskOS ships DejaVu only,
 * which has no emoji glyphs, so they would show up as empty boxes.  Drop the
 * pictographs and keep the readable name. */
static void clean_display_name(const char *in, char *out, size_t n)
{
    size_t j = 0;
    for (const char *p = in; *p; ) {
        unsigned cp = 0;
        int len = utf8_decode(p, &cp);
        int drop = (cp >= 0x1F000) || (cp >= 0x2600 && cp <= 0x27BF) ||
                   cp == 0xFE0F || cp == 0xFE0E || cp == 0x200D || cp == 0x20E3;
        if (!drop && j + (size_t)len < n) {
            memcpy(out + j, p, (size_t)len);
            j += (size_t)len;
        }
        p += len;
    }
    out[j] = 0;
    /* trim and collapse repeated spaces left behind by the removed emoji */
    char *s = out;
    while (*s == ' ') s++;
    if (s != out) memmove(out, s, strlen(s) + 1);
    char *d = out;
    for (char *q = out; *q; q++) {
        if (*q == ' ' && d > out && d[-1] == ' ') continue;
        *d++ = *q;
    }
    while (d > out && d[-1] == ' ') d--;
    *d = 0;
}

static void json_put_utf8(char *out, size_t n, size_t *j, unsigned cp)
{
    if (cp < 0x80) {
        if (*j + 1 < n) out[(*j)++] = (char)cp;
    } else if (cp < 0x800) {
        if (*j + 2 < n) {
            out[(*j)++] = (char)(0xC0 | (cp >> 6));
            out[(*j)++] = (char)(0x80 | (cp & 0x3F));
        }
    } else if (cp < 0x10000) {
        if (*j + 3 < n) {
            out[(*j)++] = (char)(0xE0 | (cp >> 12));
            out[(*j)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[(*j)++] = (char)(0x80 | (cp & 0x3F));
        }
    } else {
        if (*j + 4 < n) {
            out[(*j)++] = (char)(0xF0 | (cp >> 18));
            out[(*j)++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            out[(*j)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[(*j)++] = (char)(0x80 | (cp & 0x3F));
        }
    }
}

static void json_unescape(const char *p, const char *end, char *out, size_t n)
{
    size_t j = 0;
    while (p < end && j + 5 < n) {
        if (*p != '\\') { out[j++] = *p++; continue; }
        p++;
        if (p >= end) break;
        switch (*p) {
        case 'n': out[j++] = '\n'; p++; break;
        case 'r': out[j++] = '\r'; p++; break;
        case 't': out[j++] = '\t'; p++; break;
        case '"': case '\\': case '/': out[j++] = *p++; break;
        case 'u': {
            unsigned cp = 0;
            if (p + 4 >= end) { p++; break; }
            for (int k = 1; k <= 4; k++) {
                int c = (unsigned char)p[k];
                cp <<= 4;
                if (c >= '0' && c <= '9') cp |= (unsigned)(c - '0');
                else if (c >= 'a' && c <= 'f') cp |= (unsigned)(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') cp |= (unsigned)(c - 'A' + 10);
            }
            p += 5;
            if (cp >= 0xD800 && cp <= 0xDBFF && p + 5 < end &&
                p[0] == '\\' && p[1] == 'u') {
                unsigned lo = 0;
                for (int k = 2; k <= 5; k++) {
                    int c = (unsigned char)p[k];
                    lo <<= 4;
                    if (c >= '0' && c <= '9') lo |= (unsigned)(c - '0');
                    else if (c >= 'a' && c <= 'f') lo |= (unsigned)(c - 'a' + 10);
                    else if (c >= 'A' && c <= 'F') lo |= (unsigned)(c - 'A' + 10);
                }
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    p += 6;
                }
            }
            json_put_utf8(out, n, &j, cp);
            break;
        }
        default: out[j++] = *p++; break;
        }
    }
    out[j] = 0;
}

static int json_find_string(const char *start, const char *end, const char *key,
                            char *out, size_t n)
{
    size_t kl = strlen(key);
    const char *q = memmem(start, (size_t)(end - start), key, kl);
    if (!q || q >= end) return 0;
    q += kl;
    json_skip_ws(&q);
    if (*q != ':') return 0;
    q++;
    json_skip_ws(&q);
    if (*q != '"') return 0;
    const char *s = q + 1, *e = s;
    while (e < end) {
        if (*e == '\\') e += 2;
        else if (*e == '"') break;
        else e++;
    }
    json_unescape(s, e, out, n);
    return 1;
}

static void jitems_clear(void)
{
    njitems = 0;
}

static int parse_json_sub(const char *s)
{
    const char *p = s;
    jitems_clear();
    json_skip_ws(&p);
    if (*p != '[') return 0;
    p++;
    for (;;) {
        json_skip_ws(&p);
        if (*p == ']' || !*p) break;
        const char *st = p;
        const char *en = json_skip_value(p);
        if (!en) break;
        if (njitems == capjitems) {
            capjitems = capjitems ? capjitems * 2 : 16;
            jitems = g_realloc(jitems, sizeof(*jitems) * (size_t)capjitems);
        }
        JsonItem *it = &jitems[njitems];
        it->off = (size_t)(st - s);
        it->len = (size_t)(en - st);
        char nm[192] = "";
        char raw[192] = "";
        if (!json_find_string(st, en, "\"remarks\"", raw, sizeof(raw)))
            g_snprintf(raw, sizeof(raw), "Сервер %d", njitems + 1);
        clean_display_name(raw, nm, sizeof(nm));
        if (!nm[0])
            g_snprintf(nm, sizeof(nm), "Сервер %d", njitems + 1);
        g_strlcpy(it->name, nm, sizeof(it->name));
        njitems++;
        p = en;
        json_skip_ws(&p);
        if (*p == ',') p++;
    }
    sub_is_json = njitems > 0;
    nservers = njitems;
    return njitems;
}

static const char *item_name(int i)
{
    if (sub_is_json)
        return (i >= 0 && i < njitems) ? jitems[i].name : "";
    return (i >= 0 && i < nservers) ? servers[i].name : "";
}

/* Parse the fetched subscription: plain text or a base64 blob. */
static int parse_subscription(const char *body)
{
    char *plain = NULL;
    const char *text = body;

    g_free(sub_json);
    sub_json = NULL;
    sub_is_json = 0;
    servers_clear();
    jitems_clear();

    const char *t = body;
    while (*t == ' ' || *t == '\t' || *t == '\r' || *t == '\n') t++;
    if (*t == '[') {
        sub_json = g_strdup(body);
        return parse_json_sub(sub_json);
    }

    if (!strstr(body, "://")) {
        b64decode(body, &plain);
        if (plain) {
            const char *q = plain;
            while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
            if (*q == '[') {
                sub_json = g_strdup(plain);
                g_free(plain);
                return parse_json_sub(sub_json);
            }
            if (strstr(plain, "://")) text = plain;
        }
    }

    char *copy = g_strdup(text);
    char *save = NULL;
    for (char *line = strtok_r(copy, "\r\n", &save); line;
         line = strtok_r(NULL, "\r\n", &save)) {
        while (*line == ' ' || *line == '\t') line++;
        size_t l = strlen(line);
        while (l && (line[l - 1] == ' ' || line[l - 1] == '\t')) line[--l] = 0;
        if (!*line || *line == '#' || *line == ';') continue;
        if (!strncmp(line, "vless://", 8) || !strncmp(line, "trojan://", 9)) {
            if (!parse_uri(line)) nservers--;
        }
    }
    g_free(copy);
    g_free(plain);
    return nservers;
}

/* ---------------------------------------------------------------- DNS glue
 * Xray's autoSystemDnsToGateway needs systemd-resolved, which MuskOS does not
 * use, so the client points /etc/resolv.conf at public resolvers while the
 * tunnel is up: those queries go through 0.0.0.0/0 -> xray0 and are proxied. */
#define RESOLV       "/etc/resolv.conf"
#define RESOLV_BAK   "/etc/resolv.conf.musk-vpn"

static void dns_takeover(void)
{
    if (g_file_test(RESOLV_BAK, G_FILE_TEST_EXISTS)) return;
    char *old = NULL;
    if (g_file_get_contents(RESOLV, &old, NULL, NULL)) {
        g_file_set_contents(RESOLV_BAK, old, -1, NULL);
        g_free(old);
    } else {
        g_file_set_contents(RESOLV_BAK, "", 0, NULL);
    }
    g_file_set_contents(RESOLV,
        "# Managed by musk-vpn while the tunnel is up\n"
        "nameserver 1.1.1.1\n"
        "nameserver 8.8.8.8\n", -1, NULL);
}

static void dns_restore(void)
{
    char *old = NULL;
    if (!g_file_test(RESOLV_BAK, G_FILE_TEST_EXISTS)) return;
    if (g_file_get_contents(RESOLV_BAK, &old, NULL, NULL)) {
        if (old[0])
            g_file_set_contents(RESOLV, old, -1, NULL);
        g_free(old);
    }
    unlink(RESOLV_BAK);
}

/* ------------------------------------------------------------- persistence */

static void conf_save(void)
{
    char dir[1024], path[1200];
    conf_path(dir, sizeof(dir), "vpn.conf");
    g_snprintf(path, sizeof(path), "%s", dir);
    g_mkdir_with_parents(g_path_get_dirname(path), 0700);
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "SUBSCRIPTION=%s\n", sub_url);
    fprintf(f, "MODE=%s\n", mode);
    fprintf(f, "HWID=%s\n", hwid);
    fprintf(f, "HAPP_UA=%s\n", happ_ua);
    if (selected >= 0 && selected < nservers)
        fprintf(f, "SELECTED=%s\n", item_name(selected));
    fclose(f);
}

static void conf_load(void)
{
    char path[1024];
    conf_path(path, sizeof(path), "vpn.conf");
    char *data = read_text(path);
    if (!data) return;
    char *save = NULL;
    for (char *line = strtok_r(data, "\r\n", &save); line;
         line = strtok_r(NULL, "\r\n", &save)) {
        if (!strncmp(line, "SUBSCRIPTION=", 13))
            g_strlcpy(sub_url, line + 13, sizeof(sub_url));
        else if (!strncmp(line, "MODE=", 5))
            g_strlcpy(mode, line + 5, sizeof(mode));
        else if (!strncmp(line, "HWID=", 5))
            g_strlcpy(hwid, line + 5, sizeof(hwid));
        else if (!strncmp(line, "HAPP_UA=", 8))
            g_strlcpy(happ_ua, line + 8, sizeof(happ_ua));
    }
    g_free(data);
    if (!happ_ua[0])
        g_strlcpy(happ_ua, "Happ/2.9.0", sizeof(happ_ua));
}

static void ensure_hwid(void)
{
    if (hwid[0]) return;
    static const char al[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    unsigned char b[24];
    FILE *f = fopen("/dev/urandom", "rb");
    if (f) {
        if (fread(b, 1, sizeof(b), f) != sizeof(b))
            memset(b, 0x5A, sizeof(b));
        fclose(f);
    } else {
        for (size_t i = 0; i < sizeof(b); i++) b[i] = (unsigned char)(i * 37 + 11);
    }
    for (int i = 0; i < 24; i++) hwid[i] = al[b[i] % 62];
    hwid[24] = 0;
}

static char *selected_name(void)
{
    char path[1024];
    conf_path(path, sizeof(path), "vpn.conf");
    char *data = read_text(path);
    char *name = NULL;
    if (data) {
        char *p = strstr(data, "SELECTED=");
        if (p) {
            p += 9;
            char *e = strchr(p, '\n');
            name = e ? g_strndup(p, (gsize)(e - p)) : g_strdup(p);
        }
        g_free(data);
    }
    return name;
}

static void cache_save(const char *body)
{
    char path[1024];
    conf_path(path, sizeof(path), "vpn-sub.txt");
    g_mkdir_with_parents(g_path_get_dirname(path), 0700);
    g_file_set_contents(path, body, -1, NULL);
}

static char *cache_load(void)
{
    char path[1024];
    conf_path(path, sizeof(path), "vpn-sub.txt");
    return read_text(path);
}

/* ------------------------------------------------------------------- ping */

typedef struct { char host[256]; int port; int idx; } PingJob;

static gboolean ping_done(gpointer data)
{
    long ms = GPOINTER_TO_INT(data);
    char text[128];
    if (ms < 0)
        g_snprintf(text, sizeof(text), "Сервер не отвечает");
    else
        g_snprintf(text, sizeof(text), "Пинг: %ld мс", ms);
    if (ping_lbl) gtk_label_set_text(GTK_LABEL(ping_lbl), text);
    if (spinner) gtk_spinner_stop(GTK_SPINNER(spinner));
    return G_SOURCE_REMOVE;
}

static gpointer ping_thread(gpointer data)
{
    PingJob *job = data;
    long ms = -1;
    struct addrinfo hints, *res = NULL;
    char port[16];
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    g_snprintf(port, sizeof(port), "%d", job->port);
    if (getaddrinfo(job->host, port, &hints, &res) == 0) {
        for (struct addrinfo *ai = res; ai && ms < 0; ai = ai->ai_next) {
            int fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
            if (fd < 0) continue;
            int fl = fcntl(fd, F_GETFL, 0);
            fcntl(fd, F_SETFL, fl | O_NONBLOCK);
            gint64 t0 = g_get_monotonic_time();
            int rc = connect(fd, ai->ai_addr, ai->ai_addrlen);
            if (rc == 0) {
                ms = 0;
            } else if (errno == EINPROGRESS) {
                struct pollfd p = { fd, POLLOUT, 0 };
                if (poll(&p, 1, 2500) > 0) {
                    int err = 0;
                    socklen_t el = sizeof(err);
                    getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el);
                    if (err == 0)
                        ms = (long)((g_get_monotonic_time() - t0) / 1000);
                }
            }
            close(fd);
        }
        freeaddrinfo(res);
    }
    g_free(job);
    g_idle_add(ping_done, GINT_TO_POINTER((int)(ms < 0 ? -1 : ms)));
    return NULL;
}

/* --------------------------------------------------------------- Xray config */

static void append_stream(GString *js, const Server *s)
{
    char host[512], sni[512], pbk[256], sid[128], fp[64], path[512], hh[512],
         svc[128];
    json_escape(s->host, host, sizeof(host));
    json_escape(s->sni, sni, sizeof(sni));
    json_escape(s->pbk, pbk, sizeof(pbk));
    json_escape(s->sid, sid, sizeof(sid));
    json_escape(s->fp, fp, sizeof(fp));
    json_escape(s->path, path, sizeof(path));
    json_escape(s->hosthdr, hh, sizeof(hh));
    json_escape(s->service, svc, sizeof(svc));

    g_string_append_printf(js, "\"network\":\"%s\",", s->net[0] ? s->net : "tcp");
    if (!strcmp(s->net, "ws")) {
        g_string_append_printf(js,
            "\"wsSettings\":{\"path\":\"%s\",\"headers\":{\"Host\":\"%s\"}},",
            path, hh[0] ? hh : host);
    } else if (!strcmp(s->net, "grpc")) {
        g_string_append_printf(js, "\"grpcSettings\":{\"serviceName\":\"%s\"},", svc);
    }

    if (!strcmp(s->security, "reality")) {
        g_string_append_printf(js,
            "\"security\":\"reality\",\"realitySettings\":{\"serverName\":\"%s\","
            "\"fingerprint\":\"%s\",\"publicKey\":\"%s\",\"shortId\":\"%s\","
            "\"spiderX\":\"/\"}",
            sni, fp[0] ? fp : "chrome", pbk, sid);
    } else if (!strcmp(s->security, "tls")) {
        g_string_append_printf(js,
            "\"security\":\"tls\",\"tlsSettings\":{\"serverName\":\"%s\","
            "\"fingerprint\":\"%s\",\"allowInsecure\":false}",
            sni, fp[0] ? fp : "chrome");
    } else {
        g_string_append(js, "\"security\":\"none\"");
    }
}

static char *build_config(const Server *s)
{
    GString *js = g_string_new("{");
    char host[512] = "", id[512] = "", flow[128] = "";
    json_escape(s->host, host, sizeof(host));
    json_escape(s->id, id, sizeof(id));
    json_escape(s->flow, flow, sizeof(flow));

    g_string_append(js, "\"log\":{\"loglevel\":\"warning\"},");

    if (!strcmp(mode, "tun")) {
        g_string_append(js,
            "\"inbounds\":[{\"tag\":\"tun-in\",\"protocol\":\"tun\",\"settings\":{"
            "\"name\":\"xray0\",\"mtu\":1500,"
            "\"gateway\":[\"10.66.0.1/16\"],"
            "\"dns\":[\"1.1.1.1\"],"
            "\"autoSystemRoutingTable\":[\"0.0.0.0/0\"]}}],");
    } else {
        g_string_append(js,
            "\"inbounds\":["
            "{\"tag\":\"socks\",\"protocol\":\"socks\",\"listen\":\"127.0.0.1\","
            "\"port\":10808,\"settings\":{\"udp\":true}},"
            "{\"tag\":\"http\",\"protocol\":\"http\",\"listen\":\"127.0.0.1\","
            "\"port\":10809}],");
    }

    g_string_append(js, "\"outbounds\":[{");
    if (!strcmp(s->proto, "trojan")) {
        g_string_append_printf(js,
            "\"tag\":\"proxy\",\"protocol\":\"trojan\",\"settings\":{\"servers\":[{"
            "\"address\":\"%s\",\"port\":%d,\"password\":\"%s\"}]},"
            "\"streamSettings\":{",
            host, s->port, id);
    } else {
        g_string_append_printf(js,
            "\"tag\":\"proxy\",\"protocol\":\"vless\",\"settings\":{\"vnext\":[{"
            "\"address\":\"%s\",\"port\":%d,\"users\":[{"
            "\"id\":\"%s\",\"encryption\":\"none\",\"flow\":\"%s\"}]}]},"
            "\"streamSettings\":{",
            host, s->port, id, flow);
    }
    append_stream(js, s);
    g_string_append(js, "}},");
    g_string_append(js,
        "{\"tag\":\"direct\",\"protocol\":\"freedom\",\"settings\":{}}],");
    g_string_append(js,
        "\"routing\":{\"domainStrategy\":\"AsIs\",\"rules\":["
        "{\"type\":\"field\","
        "\"ip\":[\"10.0.0.0/8\",\"172.16.0.0/12\",\"192.168.0.0/16\","
        "\"127.0.0.0/8\",\"169.254.0.0/16\",\"::1/128\",\"fc00::/7\",\"fe80::/10\"],"
        "\"outboundTag\":\"direct\"}]}}");
    return g_string_free(js, FALSE);
}

/* ------------------------------------------------- Happ JSON config tools */

static char *json_selected_config(int idx)
{
    if (!sub_is_json || idx < 0 || idx >= njitems) return NULL;
    return g_strndup(sub_json + jitems[idx].off, jitems[idx].len);
}

/* Add a TUN inbound to a config generated by the provider.  Keeping the
 * provider's outbounds, routing and DNS rules is the whole point: that is
 * exactly what the Happ client runs. */
static char *json_add_tun(const char *cfg)
{
    static const char *tun =
        "{\"tag\":\"tun-in\",\"protocol\":\"tun\",\"settings\":{"
        "\"name\":\"xray0\",\"mtu\":1500,"
        "\"gateway\":[\"10.66.0.1/16\"],"
        "\"dns\":[\"1.1.1.1\"],"
        "\"autoSystemRoutingTable\":[\"0.0.0.0/0\"]}}";
    const char *p = strstr(cfg, "\"inbounds\"");
    if (!p) return g_strdup(cfg);
    const char *arr = strchr(p, '[');
    if (!arr) return g_strdup(cfg);
    const char *q = arr + 1;
    json_skip_ws(&q);
    GString *s = g_string_new_len(cfg, (gssize)(arr - cfg) + 1);
    g_string_append(s, tun);
    if (*q != ']') g_string_append_c(s, ',');
    g_string_append(s, arr + 1);
    return g_string_free(s, FALSE);
}

static void json_target(int idx, char *host, size_t hn, int *port)
{
    *host = 0;
    *port = 443;
    char *cfg = json_selected_config(idx);
    if (!cfg) return;
    const char *a = strstr(cfg, "\"address\"");
    if (a) {
        const char *c = strchr(a, ':');
        const char *s = c ? strchr(c, '"') : NULL;
        const char *e = s ? strchr(s + 1, '"') : NULL;
        if (s && e && e > s + 1) {
            size_t l = (size_t)(e - s - 1);
            if (l >= hn) l = hn - 1;
            memcpy(host, s + 1, l);
            host[l] = 0;
        }
        const char *pp = strstr(a, "\"port\"");
        if (pp) {
            const char *cc = strchr(pp, ':');
            if (cc) *port = atoi(cc + 1);
        }
    }
    g_free(cfg);
}

/* ---------------------------------------------------------------- VPN state */

static gboolean check_started(gpointer data)
{
    if (GPOINTER_TO_INT(data) != vpn_gen)
        return G_SOURCE_REMOVE;
    if (vpn_pid > 0 && kill(vpn_pid, 0) == 0) {
        if (spinner) gtk_spinner_stop(GTK_SPINNER(spinner));
        if (status_lbl) {
            gtk_label_set_text(GTK_LABEL(status_lbl), "Подключено");
            gtk_widget_set_name(status_lbl, "state-on");
        }
        if (power_btn) gtk_button_set_label(GTK_BUTTON(power_btn), "ВЫКЛ");
        return G_SOURCE_REMOVE;
    }
    if (spinner) gtk_spinner_stop(GTK_SPINNER(spinner));
    vpn_pid = 0;
    dns_restore();
    unlink(RUN_PID);
    if (power_btn) gtk_button_set_label(GTK_BUTTON(power_btn), "ВКЛ");
    if (status_lbl) {
        gtk_label_set_text(GTK_LABEL(status_lbl), "Не удалось подключиться");
        gtk_widget_set_name(status_lbl, "state-off");
    }
    if (ping_lbl) {
        char *log = read_text(VPN_LOG);
        char tail[400] = "";
        if (log) {
            size_t n = strlen(log);
            const char *p = n > 300 ? log + n - 300 : log;
            g_strlcpy(tail, p, sizeof(tail));
            if (tail[0] == '\n') memmove(tail, tail + 1, strlen(tail));
            g_free(log);
        }
        char msg[512];
        g_snprintf(msg, sizeof(msg), "Ошибка. Журнал: %s", VPN_LOG);
        gtk_label_set_text(GTK_LABEL(ping_lbl), msg);
        (void)tail;
    }
    return G_SOURCE_REMOVE;
}

static void stop_vpn(void)
{
    vpn_gen++;
    if (vpn_pid > 0) {
        kill(vpn_pid, SIGTERM);
        for (int i = 0; i < 20; i++) {
            int st = 0;
            if (waitpid(vpn_pid, &st, WNOHANG) == vpn_pid || kill(vpn_pid, 0) != 0)
                break;
            g_usleep(50000);
        }
        kill(vpn_pid, SIGKILL);
        waitpid(vpn_pid, NULL, WNOHANG);
    }
    vpn_pid = 0;
    unlink(RUN_PID);
    dns_restore();
    if (status_lbl) {
        gtk_label_set_text(GTK_LABEL(status_lbl), "Отключено");
        gtk_widget_set_name(status_lbl, "state-off");
    }
    if (power_btn) gtk_button_set_label(GTK_BUTTON(power_btn), "ВКЛ");
}

static int start_vpn(void)
{
    if (selected < 0 || selected >= nservers) return 0;

    g_mkdir_with_parents(RUN_DIR, 0755);
    char *cfg;
    if (sub_is_json) {
        cfg = json_selected_config(selected);
        if (!cfg) return 0;
        if (!strcmp(mode, "tun")) {
            char *with_tun = json_add_tun(cfg);
            g_free(cfg);
            cfg = with_tun;
        }
    } else {
        cfg = build_config(&servers[selected]);
    }

    /* Validate before touching the network: a bad link must not take the
     * whole UI down or leave routes behind. */
    g_file_set_contents(RUN_CONF, cfg, -1, NULL);

    if (!g_file_test(CORE, G_FILE_TEST_IS_EXECUTABLE)) {
        g_free(cfg);
        if (status_lbl)
            gtk_label_set_text(GTK_LABEL(status_lbl), "Ядро Xray не найдено");
        return 0;
    }

    gchar *test_argv[] = { (gchar *)CORE, (gchar *)"-test", (gchar *)"-c",
                           (gchar *)RUN_CONF, NULL };
    gchar *out = NULL;
    gint rc = 0;
    g_spawn_sync(NULL, test_argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL,
                 &out, NULL, &rc, NULL);
    if (rc != 0) {
        g_free(cfg);
        if (status_lbl)
            gtk_label_set_text(GTK_LABEL(status_lbl), "Ссылка повреждена или не поддерживается");
        g_free(out);
        return 0;
    }
    g_free(out);

    if (!strcmp(mode, "tun")) {
        gchar *mod[] = { (gchar *)"modprobe", (gchar *)"tun", NULL };
        g_spawn_sync(NULL, mod, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL,
                     NULL, NULL, NULL, NULL);
    }

    vpn_gen++;
    char cmd[1600];
    g_snprintf(cmd, sizeof(cmd),
               "exec %s run -c %s >>%s 2>&1", CORE, RUN_CONF, VPN_LOG);
    gchar *argv[] = { (gchar *)"/bin/sh", (gchar *)"-c", cmd, NULL };
    GError *err = NULL;
    vpn_pid = 0;
    if (!g_spawn_async(NULL, argv, NULL,
                       G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD,
                       NULL, NULL, &vpn_pid, &err)) {
        if (err) g_error_free(err);
        vpn_pid = 0;
        g_free(cfg);
        if (status_lbl)
            gtk_label_set_text(GTK_LABEL(status_lbl), "Не удалось запустить Xray");
        return 0;
    }
    g_free(cfg);
    char pidbuf[32];
    g_snprintf(pidbuf, sizeof(pidbuf), "%d\n", (int)vpn_pid);
    g_file_set_contents(RUN_PID, pidbuf, -1, NULL);
    if (!strcmp(mode, "tun"))
        dns_takeover();

    if (status_lbl) {
        gtk_label_set_text(GTK_LABEL(status_lbl), "Подключение…");
        gtk_widget_set_name(status_lbl, "state-wait");
    }
    if (power_btn) gtk_button_set_label(GTK_BUTTON(power_btn), "ОТМЕНА");
    if (spinner) gtk_spinner_start(GTK_SPINNER(spinner));
    if (ping_lbl) gtk_label_set_text(GTK_LABEL(ping_lbl), "");
    g_timeout_add(1200, check_started, GINT_TO_POINTER(vpn_gen));
    return 1;
}

/* -------------------------------------------------------------------- UI */

static const char *server_subtitle(const Server *s)
{
    static char buf[256];
    const char *sec = !strcmp(s->security, "reality") ? "REALITY" :
                      !strcmp(s->security, "tls") ? "TLS" : "NONE";
    g_snprintf(buf, sizeof(buf), "%s · %s · %s",
               !strcmp(s->proto, "trojan") ? "TROJAN" : "VLESS",
               s->net && s->net[0] ? s->net : "tcp", sec);
    for (char *p = buf; *p; p++) *p = (char)toupper((unsigned char)*p);
    return buf;
}

static void update_selected_panel(void)
{
    if (selected < 0 || selected >= nservers) {
        gtk_label_set_text(GTK_LABEL(sel_name), "Выберите сервер");
        gtk_label_set_text(GTK_LABEL(sel_sub), "Слева — список из подписки");
        gtk_widget_set_sensitive(power_btn, FALSE);
        return;
    }
    if (sub_is_json) {
        char host[160];
        int port = 443;
        gtk_label_set_text(GTK_LABEL(sel_name), item_name(selected));
        json_target(selected, host, sizeof(host), &port);
        char sub[512];
        if (host[0])
            g_snprintf(sub, sizeof(sub), "Happ · Xray · %s:%d", host, port);
        else
            g_snprintf(sub, sizeof(sub), "Happ · Xray · готовый профиль");
        gtk_label_set_text(GTK_LABEL(sel_sub), sub);
        gtk_widget_set_sensitive(power_btn, TRUE);
        conf_save();
        return;
    }

    const Server *s = &servers[selected];
    gtk_label_set_text(GTK_LABEL(sel_name), s->name);
    char sub[512];
    g_snprintf(sub, sizeof(sub), "%s · %s:%d", server_subtitle(s), s->host, s->port);
    gtk_label_set_text(GTK_LABEL(sel_sub), sub);
    gtk_widget_set_sensitive(power_btn, TRUE);
    conf_save();
}

static void on_row_selected(GtkListBox *box, GtkListBoxRow *row, gpointer data)
{
    (void)box;
    (void)data;
    if (!row) return;
    int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "srv"));
    if (idx >= 0 && idx < nservers) {
        selected = idx;
        update_selected_panel();
        if (ping_lbl) gtk_label_set_text(GTK_LABEL(ping_lbl), "");
    }
}

static GtkWidget *make_row(int idx)
{
    const char *nm = item_name(idx);
    char desc[256];
    if (sub_is_json) {
        char host[160];
        int port = 443;
        json_target(idx, host, sizeof(host), &port);
        if (host[0])
            g_snprintf(desc, sizeof(desc), "HAPP · XRAY · %s:%d", host, port);
        else
            g_snprintf(desc, sizeof(desc), "HAPP · XRAY");
    } else {
        g_strlcpy(desc, server_subtitle(&servers[idx]), sizeof(desc));
    }

    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget *av = gtk_label_new(NULL);
    char letter[8];
    if (sub_is_json)
        g_strlcpy(letter, "H", sizeof(letter));
    else
        g_snprintf(letter, sizeof(letter), "%c", nm[0] ? nm[0] : '?');
    char *mk = g_markup_printf_escaped(
        "<span size='large' weight='bold' foreground='#0B0E13'>%s</span>", letter);
    gtk_label_set_markup(GTK_LABEL(av), mk);
    g_free(mk);
    gtk_widget_set_name(av, "avatar");
    gtk_widget_set_valign(av, GTK_ALIGN_CENTER);

    GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget *n = gtk_label_new(nm);
    gtk_label_set_xalign(GTK_LABEL(n), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(n), PANGO_ELLIPSIZE_END);
    gtk_widget_set_name(n, "row-title");
    GtkWidget *sub = gtk_label_new(desc);
    gtk_label_set_xalign(GTK_LABEL(sub), 0.0f);
    gtk_widget_set_name(sub, "row-sub");
    gtk_box_pack_start(GTK_BOX(v), n, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(v), sub, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(h), av, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(h), v, TRUE, TRUE, 0);
    gtk_container_set_border_width(GTK_CONTAINER(h), 10);
    gtk_container_add(GTK_CONTAINER(row), h);

    char *tip = g_strdup_printf("%s", nm);
    gtk_widget_set_tooltip_text(row, tip);
    g_free(tip);
    g_object_set_data(G_OBJECT(row), "srv", GINT_TO_POINTER(idx));
    return row;
}

static void item_hay(int i, char *out, size_t n)
{
    if (sub_is_json) {
        char host[160];
        int port = 443;
        json_target(i, host, sizeof(host), &port);
        g_snprintf(out, n, "%s %s happ xray", item_name(i), host);
    } else {
        g_snprintf(out, n, "%s %s %s", servers[i].name, servers[i].host,
                   servers[i].proto);
    }
}

static void rebuild_list(void)
{
    GList *kids = gtk_container_get_children(GTK_CONTAINER(list));
    for (GList *k = kids; k; k = k->next)
        gtk_widget_destroy(GTK_WIDGET(k->data));
    g_list_free(kids);

    const char *q = gtk_entry_get_text(GTK_ENTRY(search));
    char needle[128] = "";
    g_strlcpy(needle, q ? q : "", sizeof(needle));
    for (char *p = needle; *p; p++) *p = (char)tolower((unsigned char)*p);

    int shown = 0, first = -1;
    for (int i = 0; i < nservers; i++) {
        char hay[512];
        item_hay(i, hay, sizeof(hay));
        for (char *p = hay; *p; p++) *p = (char)tolower((unsigned char)*p);
        if (needle[0] && !strstr(hay, needle)) continue;
        gtk_list_box_insert(GTK_LIST_BOX(list), make_row(i), -1);
        shown++;
        if (first < 0) first = i;
    }
    gtk_widget_show_all(list);

    if (hint_lbl) {
        gtk_widget_set_visible(hint_lbl, nservers == 0);
        if (nservers == 0 && sub_url[0])
            gtk_label_set_text(GTK_LABEL(hint_lbl),
                               "Список пуст. Нажмите «Обновить», чтобы загрузить подписку.");
        else if (nservers == 0)
            gtk_label_set_text(GTK_LABEL(hint_lbl),
                               "Добавьте ссылку на подписку — как в Happ.");
    }

    if (selected >= 0 && selected < nservers) {
        /* reselect the row of the current server */
        int pos = 0;
        for (int i = 0; i < nservers; i++) {
            if (i == selected) break;
            char hay[512];
            item_hay(i, hay, sizeof(hay));
            for (char *p = hay; *p; p++) *p = (char)tolower((unsigned char)*p);
            if (!needle[0] || strstr(hay, needle)) pos++;
        }
        GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), pos);
        if (row) gtk_list_box_select_row(GTK_LIST_BOX(list), row);
    } else if (first >= 0) {
        GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), 0);
        if (row) gtk_list_box_select_row(GTK_LIST_BOX(list), row);
    }
}

/* subscription fetch in a worker thread */
typedef struct { char *url; } SubJob;

static gboolean sub_fetched(gpointer data)
{
    char *body = data;
    if (spinner) gtk_spinner_stop(GTK_SPINNER(spinner));
    if (!body) {
        if (status_lbl) gtk_label_set_text(GTK_LABEL(status_lbl), "Не удалось загрузить подписку");
        return G_SOURCE_REMOVE;
    }
    int n = parse_subscription(body);
    if (n > 0) {
        cache_save(body);
        char *prev = selected_name();
        selected = 0;
        if (prev) {
            for (int i = 0; i < nservers; i++)
                if (!strcmp(item_name(i), prev)) { selected = i; break; }
            g_free(prev);
        }
        rebuild_list();
        update_selected_panel();
        if (status_lbl) {
            char msg[128];
            g_snprintf(msg, sizeof(msg), "Загружено серверов: %d", n);
            gtk_label_set_text(GTK_LABEL(status_lbl), msg);
        }
    } else {
        if (status_lbl) gtk_label_set_text(GTK_LABEL(status_lbl), "В подписке нет серверов");
    }
    g_free(body);
    return G_SOURCE_REMOVE;
}

static gpointer sub_thread(gpointer data)
{
    SubJob *job = data;
    char tmpl[] = "/tmp/musk-vpn-sub-XXXXXX";
    int fd = g_mkstemp(tmpl);
    char *result = NULL;
    if (fd >= 0) {
        close(fd);
        unlink(tmpl);
        char cmd[3072];
        g_snprintf(cmd, sizeof(cmd),
                   "wget -q -T 30 -O '%s' "
                   "--header='User-Agent: %s' "
                   "--header='x-hwid: %s' "
                   "--header='x-device-os: Windows' "
                   "--header='x-ver-os: 10.0' "
                   "--header='x-device-model: MuskOS' "
                   "--header='Accept: */*' '%s'",
                   tmpl, happ_ua, hwid, job->url);
        gchar *argv[] = { (gchar *)"/bin/sh", (gchar *)"-c", cmd, NULL };
        gint rc = 0;
        g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL,
                     NULL, NULL, &rc, NULL);
        if (rc == 0) {
            gsize len = 0;
            if (g_file_get_contents(tmpl, &result, &len, NULL) && len < 4 * 1024 * 1024)
                result = result;
            else { g_free(result); result = NULL; }
        }
        unlink(tmpl);
    }
    g_free(job->url);
    g_free(job);
    g_idle_add(sub_fetched, result);
    return NULL;
}

static void fetch_subscription(void)
{
    if (!sub_url[0]) return;
    if (spinner) gtk_spinner_start(GTK_SPINNER(spinner));
    if (status_lbl) gtk_label_set_text(GTK_LABEL(status_lbl), "Загрузка подписки…");
    SubJob *job = g_new0(SubJob, 1);
    job->url = g_strdup(sub_url);
    g_thread_unref(g_thread_new("vpn-sub", sub_thread, job));
}

static void on_subscribe(GtkButton *b, gpointer data)
{
    (void)b;
    (void)data;
    GtkWidget *dlg = gtk_dialog_new_with_buttons("Подписка VPN", GTK_WINDOW(window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        "Отмена", GTK_RESPONSE_CANCEL, "Сохранить", GTK_RESPONSE_ACCEPT, NULL);
    gtk_window_set_default_size(GTK_WINDOW(dlg), 560, -1);
    GtkWidget *box = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    GtkWidget *lbl = gtk_label_new("Ссылка на подписку (vless/vmess/trojan):");
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "https://provider.example/sub/...");
    gtk_entry_set_text(GTK_ENTRY(entry), sub_url);
    gtk_box_pack_start(GTK_BOX(box), lbl, FALSE, FALSE, 8);
    gtk_box_pack_start(GTK_BOX(box), entry, FALSE, FALSE, 4);
    gtk_widget_show_all(dlg);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        g_strlcpy(sub_url, gtk_entry_get_text(GTK_ENTRY(entry)), sizeof(sub_url));
        conf_save();
        fetch_subscription();
    }
    gtk_widget_destroy(dlg);
}

static void on_refresh(GtkButton *b, gpointer data)
{
    (void)b;
    (void)data;
    if (!sub_url[0]) on_subscribe(NULL, NULL);
    else fetch_subscription();
}

static void on_search(GtkEditable *e, gpointer data)
{
    (void)e;
    (void)data;
    rebuild_list();
}

static void on_ping(GtkButton *b, gpointer data)
{
    (void)b;
    (void)data;
    if (selected < 0 || selected >= nservers) return;
    if (ping_timeout) { g_source_remove(ping_timeout); ping_timeout = 0; }
    PingJob *job = g_new0(PingJob, 1);
    if (sub_is_json) {
        json_target(selected, job->host, sizeof(job->host), &job->port);
    } else {
        g_strlcpy(job->host, servers[selected].host, sizeof(job->host));
        job->port = servers[selected].port;
    }
    job->idx = selected;
    if (ping_lbl) gtk_label_set_text(GTK_LABEL(ping_lbl), "Проверка…");
    if (spinner) gtk_spinner_start(GTK_SPINNER(spinner));
    g_thread_unref(g_thread_new("vpn-ping", ping_thread, job));
}

static void on_power(GtkButton *b, gpointer data)
{
    (void)b;
    (void)data;
    if (vpn_pid > 0) {
        stop_vpn();
        return;
    }
    if (selected < 0) return;
    if (!strcmp(mode, "tun") && geteuid() != 0) {
        if (status_lbl)
            gtk_label_set_text(GTK_LABEL(status_lbl),
                               "Для TUN-режима нужны права root — включён прокси");
        g_strlcpy(mode, "proxy", sizeof(mode));
        if (mode_switch) gtk_switch_set_active(GTK_SWITCH(mode_switch), FALSE);
    }
    start_vpn();
}

static void on_mode(GtkSwitch *sw, GParamSpec *ps, gpointer data)
{
    (void)ps;
    (void)data;
    g_strlcpy(mode, gtk_switch_get_active(sw) ? "tun" : "proxy", sizeof(mode));
    conf_save();
    if (status_lbl)
        gtk_label_set_text(GTK_LABEL(status_lbl),
            !strcmp(mode, "tun") ? "Режим: весь трафик через VPN"
                                 : "Режим: локальный прокси 127.0.0.1:10808");
}

static void on_destroy(GtkWidget *w, gpointer data)
{
    (void)w;
    (void)data;
    stop_vpn();
    gtk_main_quit();
}

static void install_css(void)
{
    static const char *css =
        "window { background-color: #0B0E13; }\n"
        "headerbar, .titlebar { background-color: #0B0E13; }\n"
        "label { color: #F2F5FA; }\n"
        ".dim, #row-sub, #hint { color: #8B96A8; }\n"
        "#row-title { color: #F2F5FA; font-weight: 600; }\n"
        "#row-sub { color: #8B96A8; font-size: 10px; }\n"
        "#avatar { background-color: #D9AE63; border-radius: 16px; "
        "min-width: 32px; min-height: 32px; padding: 0; }\n"
        "list { background-color: #0B0E13; }\n"
        "list row { background-color: #11151C; border-radius: 10px; margin: 3px 6px; }\n"
        "list row:hover { background-color: #161C25; }\n"
        "list row:selected { background-color: #1B2230; }\n"
        "list row:selected #row-title { color: #F2D49B; }\n"
        "entry, searchentry { background-color: #12161D; color: #F2F5FA; "
        "border: 1px solid #242B36; border-radius: 9px; padding: 6px 10px; }\n"
        "button { background-image: none; background-color: #171C25; color: #E8EDF5; "
        "border: 1px solid #2A3240; border-radius: 9px; padding: 7px 14px; }\n"
        "button:hover { background-color: #1E2530; }\n"
        "#power { background-color: #141A23; border: 2px solid #D9AE63; "
        "border-radius: 62px; min-width: 124px; min-height: 124px; "
        "font-size: 19px; font-weight: 700; color: #F2D49B; }\n"
        "#power:hover { background-color: #1C2430; }\n"
        "#state-on { color: #5FD0A0; font-weight: 600; }\n"
        "#state-off { color: #9AA5B5; }\n"
        "#state-wait { color: #E7B15A; }\n"
        "#panel { background-color: #0F131A; border-left: 1px solid #1C222C; }\n"
        "switch { background-color: #242B36; border-radius: 12px; }\n"
        "switch:checked { background-color: #D9AE63; }\n"
        "spinner { color: #D9AE63; }\n";
    GtkCssProvider *p = gtk_css_provider_new();
    gtk_css_provider_load_from_data(p, css, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(p), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(p);
}

static GtkWidget *build_ui(void)
{
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_container_set_border_width(GTK_CONTAINER(head), 18);

    GtkWidget *title = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(title),
        "<span size='x-large' weight='bold'>VPN</span> "
        "<span foreground='#8B96A8'>MuskOS</span>");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(head), title, FALSE, FALSE, 0);

    spinner = gtk_spinner_new();
    gtk_widget_set_valign(spinner, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(head), spinner, FALSE, FALSE, 0);

    status_lbl = gtk_label_new("Отключено");
    gtk_widget_set_name(status_lbl, "state-off");
    gtk_widget_set_halign(status_lbl, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(head), status_lbl, FALSE, FALSE, 0);

    GtkWidget *sp = gtk_label_new("");
    gtk_box_pack_start(GTK_BOX(head), sp, TRUE, TRUE, 0);

    refresh_btn = gtk_button_new_with_label("Обновить");
    sub_btn = gtk_button_new_with_label("Подписка");
    gtk_box_pack_end(GTK_BOX(head), refresh_btn, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(head), sub_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), head, FALSE, FALSE, 0);

    GtkWidget *sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_box_pack_start(GTK_BOX(root), sep, FALSE, FALSE, 0);

    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_pack_start(GTK_BOX(root), body, TRUE, TRUE, 0);

    /* left column */
    GtkWidget *left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_size_request(left, 400, -1);
    gtk_container_set_border_width(GTK_CONTAINER(left), 12);

    search = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(search), "Поиск сервера");
    gtk_box_pack_start(GTK_BOX(left), search, FALSE, FALSE, 0);

    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_SINGLE);
    gtk_container_add(GTK_CONTAINER(scroll), list);
    gtk_box_pack_start(GTK_BOX(left), scroll, TRUE, TRUE, 0);

    hint_lbl = gtk_label_new("Добавьте ссылку на подписку — как в Happ.");
    gtk_label_set_line_wrap(GTK_LABEL(hint_lbl), TRUE);
    gtk_label_set_xalign(GTK_LABEL(hint_lbl), 0.0f);
    gtk_widget_set_name(hint_lbl, "hint");
    gtk_box_pack_start(GTK_BOX(left), hint_lbl, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(body), left, FALSE, FALSE, 0);

    /* right column */
    GtkWidget *right = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_name(right, "panel");
    gtk_container_set_border_width(GTK_CONTAINER(right), 26);
    gtk_widget_set_hexpand(right, TRUE);

    GtkWidget *modebox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *mlabel = gtk_label_new("Весь трафик через VPN (TUN)");
    gtk_label_set_xalign(GTK_LABEL(mlabel), 0.0f);
    gtk_widget_set_name(mlabel, "dim");
    mode_switch = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(mode_switch), !strcmp(mode, "tun"));
    gtk_widget_set_halign(mode_switch, GTK_ALIGN_END);
    gtk_box_pack_start(GTK_BOX(modebox), mlabel, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(modebox), mode_switch, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(right), modebox, FALSE, FALSE, 0);

    GtkWidget *spacer = gtk_label_new("");
    gtk_box_pack_start(GTK_BOX(right), spacer, TRUE, TRUE, 0);

    power_btn = gtk_button_new_with_label("ВКЛ");
    gtk_widget_set_name(power_btn, "power");
    gtk_widget_set_halign(power_btn, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(right), power_btn, FALSE, FALSE, 0);

    sel_name = gtk_label_new("Выберите сервер");
    gtk_widget_set_name(sel_name, "row-title");
    gtk_label_set_ellipsize(GTK_LABEL(sel_name), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(right), sel_name, FALSE, FALSE, 6);

    sel_sub = gtk_label_new("Слева — список из подписки");
    gtk_widget_set_name(sel_sub, "dim");
    gtk_box_pack_start(GTK_BOX(right), sel_sub, FALSE, FALSE, 0);

    GtkWidget *ping = gtk_button_new_with_label("Тест пинга");
    gtk_widget_set_halign(ping, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(right), ping, FALSE, FALSE, 8);

    ping_lbl = gtk_label_new("");
    gtk_widget_set_name(ping_lbl, "dim");
    gtk_box_pack_start(GTK_BOX(right), ping_lbl, FALSE, FALSE, 0);

    GtkWidget *spacer2 = gtk_label_new("");
    gtk_box_pack_start(GTK_BOX(right), spacer2, TRUE, TRUE, 0);

    GtkWidget *foot = gtk_label_new("Xray core · VLESS / Reality · Trojan");
    gtk_widget_set_name(foot, "dim");
    gtk_widget_set_halign(foot, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(right), foot, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(body), right, TRUE, TRUE, 0);

    g_signal_connect(search, "changed", G_CALLBACK(on_search), NULL);
    g_signal_connect(list, "row-selected", G_CALLBACK(on_row_selected), NULL);
    g_signal_connect(sub_btn, "clicked", G_CALLBACK(on_subscribe), NULL);
    g_signal_connect(refresh_btn, "clicked", G_CALLBACK(on_refresh), NULL);
    g_signal_connect(power_btn, "clicked", G_CALLBACK(on_power), NULL);
    g_signal_connect(ping, "clicked", G_CALLBACK(on_ping), NULL);
    g_signal_connect(mode_switch, "notify::active", G_CALLBACK(on_mode), NULL);
    g_signal_connect(window, "destroy", G_CALLBACK(on_destroy), NULL);

    gtk_widget_set_sensitive(power_btn, FALSE);
    return root;
}

int main(int argc, char **argv)
{
    if (argc >= 3 && (!strcmp(argv[1], "--list") || !strcmp(argv[1], "--dump-json"))) {
        char *body = NULL;
        if (!g_file_get_contents(argv[2], &body, NULL, NULL)) {
            fprintf(stderr, "musk-vpn: cannot read %s\n", argv[2]);
            return 1;
        }
        int n = parse_subscription(body);
        g_free(body);
        if (!strcmp(argv[1], "--list")) {
            for (int i = 0; i < n; i++)
                printf("%d\t%s\n", i, item_name(i));
            return n > 0 ? 0 : 1;
        }
        int idx = argc >= 4 ? atoi(argv[3]) : 0;
        char *cfg = json_selected_config(idx);
        if (!cfg) return 1;
        char *with_tun = json_add_tun(cfg);
        fputs(with_tun, stdout);
        g_free(with_tun);
        g_free(cfg);
        return 0;
    }
    if (argc >= 3 && !strcmp(argv[1], "--dump")) {
        if (!parse_uri(argv[2]) || nservers < 1) {
            fprintf(stderr, "musk-vpn: cannot parse the link\n");
            return 1;
        }
        char *cfg = build_config(&servers[0]);
        fputs(cfg, stdout);
        g_free(cfg);
        return 0;
    }
    gtk_init(&argc, &argv);
    install_css();

    conf_load();
    ensure_hwid();
    conf_save();
    dns_restore();
    char *cache = cache_load();
    if (cache) {
        parse_subscription(cache);
        g_free(cache);
    }
    if (!strcmp(mode, "tun") && geteuid() != 0)
        g_strlcpy(mode, "proxy", sizeof(mode));

    window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window), "VPN MuskOS");
    gtk_window_set_default_size(GTK_WINDOW(window), 1000, 640);
    gtk_window_set_position(GTK_WINDOW(window), GTK_WIN_POS_CENTER);
    gtk_window_set_icon_from_file(GTK_WINDOW(window),
        "/usr/share/muskos/icons/vpn-128.png", NULL);

    gtk_container_add(GTK_CONTAINER(window), build_ui());

    /* restore the previous selection */
    if (nservers > 0) {
        char *prev = selected_name();
        selected = 0;
        if (prev) {
            for (int i = 0; i < nservers; i++)
                if (!strcmp(item_name(i), prev)) { selected = i; break; }
            g_free(prev);
        }
    }
    rebuild_list();
    update_selected_panel();

    gtk_widget_show_all(window);
    if (hint_lbl) gtk_widget_set_visible(hint_lbl, nservers == 0);

    if (nservers == 0 && sub_url[0])
        fetch_subscription();

    gtk_main();
    return 0;
}
