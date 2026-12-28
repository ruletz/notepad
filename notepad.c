/*
 * Native Notepad - no-CRT Win32 Notepad replacement.
 * Build: see build.bat (MSVC cl, /NODEFAULTLIB, kernel32/user32/gdi32 only).
 */
#define _WIN32_WINNT 0x0A00
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <emmintrin.h>

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef int i32;
typedef unsigned long long u64;

/* ---------------- tiny C runtime helpers (no CRT) ---------------- */
void* __cdecl memcpy(void* d, const void* s, size_t n) {
    u8* a = (u8*)d; const u8* b = (const u8*)s;
    while (n--) *a++ = *b++;
    return d;
}
void* __cdecl memset(void* d, int c, size_t n) {
    u8* a = (u8*)d;
    while (n--) *a++ = (u8)c;
    return d;
}
int __cdecl memcmp(const void* a, const void* b, size_t n) {
    const u8* x = (const u8*)a; const u8* y = (const u8*)b;
    while (n--) { if (*x != *y) return (int)*x - (int)*y; x++; y++; }
    return 0;
}
static void* memmove_(void* d, const void* s, size_t n) {
    u8* a = (u8*)d; const u8* b = (const u8*)s;
    if (a < b) { while (n--) *a++ = *b++; }
    else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}

static void* xalloc(size_t n) {
    if (!n) n = 1;
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n);
}
static void* xrealloc(void* p, size_t n) {
    if (!n) n = 1;
    if (!p) return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n);
    return HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, p, n);
}
static void xfree(void* p) { if (p) HeapFree(GetProcessHeap(), 0, p); }

static u32 slen(const char* s) { u32 n = 0; while (s[n]) n++; return n; }
static u32 wlen(const wchar_t* s) { u32 n = 0; while (s[n]) n++; return n; }
static void wcopy(wchar_t* d, const wchar_t* s, u32 cap) {
    u32 i = 0; if (!cap) return;
    while (i + 1 < cap && s[i]) { d[i] = s[i]; i++; }
    d[i] = 0;
}
static void acopy(char* d, const char* s, u32 cap) {
    u32 i = 0; if (!cap) return;
    while (i + 1 < cap && s[i]) { d[i] = s[i]; i++; }
    d[i] = 0;
}

static int utf8_decode(const u8* s, u32 n, const u8** next, u32* cp) {
    if (!n) { *next = s; *cp = 0; return 0; }
    u8 c = s[0];
    if (c < 0x80) { *next = s + 1; *cp = c; return 1; }
    if ((c & 0xE0) == 0xC0 && n >= 2) { *next = s + 2; *cp = ((u32)(c & 0x1F) << 6) | (s[1] & 0x3F); return 2; }
    if ((c & 0xF0) == 0xE0 && n >= 3) { *next = s + 3; *cp = ((u32)(c & 0x0F) << 12) | ((u32)(s[1] & 0x3F) << 6) | (s[2] & 0x3F); return 3; }
    if ((c & 0xF8) == 0xF0 && n >= 4) { *next = s + 4; *cp = ((u32)(c & 0x07) << 18) | ((u32)(s[1] & 0x3F) << 12) | ((u32)(s[2] & 0x3F) << 6) | (s[3] & 0x3F); return 4; }
    *next = s + 1; *cp = 0xFFFD; return 1;
}
static u32 utf8_encode(u32 cp, u8* out) {
    if (cp < 0x80) { out[0] = (u8)cp; return 1; }
    if (cp < 0x800) { out[0] = (u8)(0xC0 | (cp >> 6)); out[1] = (u8)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000) { out[0] = (u8)(0xE0 | (cp >> 12)); out[1] = (u8)(0x80 | ((cp >> 6) & 0x3F)); out[2] = (u8)(0x80 | (cp & 0x3F)); return 3; }
    out[0] = (u8)(0xF0 | (cp >> 18)); out[1] = (u8)(0x80 | ((cp >> 12) & 0x3F)); out[2] = (u8)(0x80 | ((cp >> 6) & 0x3F)); out[3] = (u8)(0x80 | (cp & 0x3F)); return 4;
}

/* ---------------- SIMD lazy newline helpers ---------------- */
static u32 popcount32(u32 v) {
    v = v - ((v >> 1) & 0x55555555u);
    v = (v & 0x33333333u) + ((v >> 2) & 0x33333333u);
    return (((v + (v >> 4)) & 0x0F0F0F0Fu) * 0x01010101u) >> 24;
}
static u32 count_nl(const u8* p, u32 n) {
    u32 c = 0; u32 i = 0;
    __m128i nl = _mm_set1_epi8('\n');
    for (; i + 16 <= n; i += 16) {
        __m128i v = _mm_loadu_si128((const __m128i*)(p + i));
        int m = _mm_movemask_epi8(_mm_cmpeq_epi8(v, nl));
        c += popcount32((u32)m);
    }
    for (; i < n; i++) if (p[i] == '\n') c++;
    return c;
}
static u32 find_nl(const u8* p, u32 n) {
    u32 i = 0;
    __m128i nl = _mm_set1_epi8('\n');
    for (; i + 16 <= n; i += 16) {
        __m128i v = _mm_loadu_si128((const __m128i*)(p + i));
        int m = _mm_movemask_epi8(_mm_cmpeq_epi8(v, nl));
        if (m) { u32 j = 0; while (!((m >> j) & 1)) j++; return i + j; }
    }
    for (; i < n; i++) if (p[i] == '\n') return i;
    return n;
}

/* ---------------- B-Tree Piece Tree ---------------- */
#define PT_MAX 16
#define SRC_ORIG 0
#define SRC_APP 1

typedef struct Piece {
    u32 start;
    u32 len;
    u32 nl;
    u8 src;
    u8 nlKnown;
    u8 pad[2];
} Piece;

typedef struct Node {
    u8 leaf;
    u8 nlValid;
    u16 n;
    u32 bytes;
    u32 nl;
    struct Node* ch[PT_MAX];
    Piece pcs[PT_MAX];
} Node;

typedef struct PT {
    Node* root;
    const u8* orig;
    u32 origLen;
    u8* app;
    u32 appLen;
    u32 appCap;
    u32 total;
} PT;

static Node* node_new(void) { return (Node*)xalloc(sizeof(Node)); }
static const u8* piece_ptr(PT* pt, const Piece* pc) {
    return (pc->src == SRC_APP ? pt->app : pt->orig) + pc->start;
}
static u32 piece_nl(PT* pt, Piece* pc) {
    if (!pc->nlKnown) {
        pc->nl = count_nl(piece_ptr(pt, pc), pc->len);
        pc->nlKnown = 1;
    }
    return pc->nl;
}
static void node_recalc(Node* n) {
    u32 b = 0;
    if (n->leaf) {
        for (u32 i = 0; i < n->n; i++) b += n->pcs[i].len;
    } else {
        for (u32 i = 0; i < n->n; i++) b += n->ch[i]->bytes;
    }
    n->bytes = b;
    n->nlValid = 0;
}
static u32 node_nl(PT* pt, Node* n) {
    if (n->nlValid) return n->nl;
    u32 s = 0;
    if (n->leaf) {
        for (u32 i = 0; i < n->n; i++) s += piece_nl(pt, &n->pcs[i]);
    } else {
        for (u32 i = 0; i < n->n; i++) s += node_nl(pt, n->ch[i]);
    }
    n->nl = s;
    n->nlValid = 1;
    return s;
}

static void insert_rec(PT* pt, Node* n, u32 pos, Piece np, Node** rightOut) {
    (void)pt;
    *rightOut = 0;
    if (n->leaf) {
        Piece tmp[PT_MAX * 2 + 2];
        u32 cnt = 0, cum = 0;
        int inserted = 0;
        for (u32 i = 0; i < n->n; i++) {
            Piece pc = n->pcs[i];
            if (!inserted && pos < cum + pc.len) {
                if (pos > cum) {
                    Piece l = pc, r = pc;
                    l.len = pos - cum; l.nlKnown = 0;
                    r.start = pc.start + l.len; r.len = pc.len - l.len; r.nlKnown = 0;
                    tmp[cnt++] = l;
                    tmp[cnt++] = np;
                    tmp[cnt++] = r;
                } else {
                    tmp[cnt++] = np;
                    tmp[cnt++] = pc;
                }
                inserted = 1;
            } else if (!inserted && pos == cum + pc.len) {
                tmp[cnt++] = pc;
                tmp[cnt++] = np;
                inserted = 1;
            } else {
                tmp[cnt++] = pc;
            }
            cum += pc.len;
        }
        if (!inserted) tmp[cnt++] = np;
        if (cnt > PT_MAX) {
            u32 left = cnt / 2;
            Node* r = node_new();
            r->leaf = 1;
            r->n = (u16)(cnt - left);
            for (u32 i = 0; i < r->n; i++) r->pcs[i] = tmp[left + i];
            n->n = (u16)left;
            for (u32 i = 0; i < n->n; i++) n->pcs[i] = tmp[i];
            node_recalc(n); node_recalc(r);
            *rightOut = r;
        } else {
            n->n = (u16)cnt;
            for (u32 i = 0; i < cnt; i++) n->pcs[i] = tmp[i];
            node_recalc(n);
        }
        return;
    }
    u32 cum = 0, idx = 0;
    if (n->n == 0) { idx = 0; }
    else {
        idx = n->n - 1;
        for (u32 i = 0; i < n->n; i++) {
            if (pos <= cum + n->ch[i]->bytes) { idx = i; break; }
            cum += n->ch[i]->bytes;
        }
    }
    Node* r = 0;
    insert_rec(pt, n->ch[idx], pos - cum, np, &r);
    if (r) {
        for (u32 i = n->n; i > idx + 1; i--) n->ch[i] = n->ch[i - 1];
        n->ch[idx + 1] = r;
        n->n++;
        if (n->n > PT_MAX) {
            u32 left = n->n / 2;
            Node* nr = node_new();
            nr->leaf = 0;
            nr->n = (u16)(n->n - left);
            for (u32 i = 0; i < nr->n; i++) nr->ch[i] = n->ch[left + i];
            n->n = (u16)left;
            node_recalc(n); node_recalc(nr);
            *rightOut = nr;
        } else node_recalc(n);
    } else node_recalc(n);
}

static void pt_insert(PT* pt, u32 pos, Piece np) {
    if (!pt->root) pt->root = node_new();
    if (pos > pt->total) pos = pt->total;
    Node* r = 0;
    Node* root = pt->root;
    if (root->n == PT_MAX && root->leaf) {
        /* split root leaf proactively to keep insert_rec simple */
        Node* nr = node_new(); nr->leaf = 1;
        u32 left = root->n / 2;
        nr->n = (u16)(root->n - left);
        for (u32 i = 0; i < nr->n; i++) nr->pcs[i] = root->pcs[left + i];
        root->n = (u16)left;
        node_recalc(root); node_recalc(nr);
        Node* top = node_new(); top->leaf = 0; top->n = 2; top->ch[0] = root; top->ch[1] = nr; node_recalc(top);
        pt->root = top;
    }
    insert_rec(pt, pt->root, pos, np, &r);
    if (r) {
        Node* top = node_new(); top->leaf = 0; top->n = 2; top->ch[0] = pt->root; top->ch[1] = r; node_recalc(top);
        pt->root = top;
    }
    pt->total += np.len;
}

static void delete_leaf(Node* n, u32 start, u32 end, u32 base) {
    Piece tmp[PT_MAX * 2 + 2];
    u32 cnt = 0, cum = 0;
    for (u32 i = 0; i < n->n; i++) {
        Piece pc = n->pcs[i];
        u32 s = base + cum, e = s + pc.len;
        cum += pc.len;
        if (e <= start || s >= end) { tmp[cnt++] = pc; continue; }
        if (s < start) {
            Piece l = pc; l.len = start - s; l.nlKnown = 0; tmp[cnt++] = l;
        }
        if (e > end) {
            u32 cut = (end > s) ? (end - s) : 0;
            Piece r = pc; r.start = pc.start + cut; r.len = e - end; r.nlKnown = 0; tmp[cnt++] = r;
        }
    }
    n->n = (u16)cnt;
    for (u32 i = 0; i < cnt; i++) n->pcs[i] = tmp[i];
    node_recalc(n);
}

static void delete_rec(PT* pt, Node* n, u32 start, u32 end, u32 base) {
    (void)pt;
    if (n->leaf) { delete_leaf(n, start, end, base); return; }
    u32 cum = 0;
    Node* keep[PT_MAX];
    u32 out = 0;
    for (u32 i = 0; i < n->n; i++) {
        Node* ch = n->ch[i];
        u32 cs = base + cum, ce = cs + ch->bytes;
        cum += ch->bytes;
        if (!(ce <= start || cs >= end)) delete_rec(pt, ch, start, end, cs);
        if (ch->bytes > 0 || !ch->leaf) keep[out++] = ch;
    }
    n->n = (u16)out;
    for (u32 i = 0; i < out; i++) n->ch[i] = keep[i];
    node_recalc(n);
}

static void pt_delete(PT* pt, u32 start, u32 end) {
    if (!pt->root || start >= end) return;
    if (end > pt->total) end = pt->total;
    if (start >= end) return;
    delete_rec(pt, pt->root, start, end, 0);
    if (!pt->root->leaf) {
        while (!pt->root->leaf && pt->root->n == 1) {
            Node* old = pt->root;
            pt->root = old->ch[0];
            xfree(old);
        }
        if (!pt->root->leaf && pt->root->n == 0) {
            Node* old = pt->root;
            pt->root = node_new();
            xfree(old);
        }
    }
    pt->total = pt->root->bytes;
}

static u32 app_append(PT* pt, const u8* data, u32 len) {
    u32 old = pt->appLen;
    if (pt->appLen + len > pt->appCap) {
        u32 nc = pt->appCap ? pt->appCap : 4096;
        while (nc < pt->appLen + len) nc *= 2;
        pt->app = (u8*)xrealloc(pt->app, nc);
        pt->appCap = nc;
    }
    memcpy(pt->app + old, data, len);
    pt->appLen += len;
    return old;
}

static int extend_rec(Node* n, u32 pos, u32 oldAppLen, u32 addLen, u32 base) {
    if (n->leaf) {
        u32 cum = 0;
        for (u32 i = 0; i < n->n; i++) {
            Piece* pc = &n->pcs[i];
            u32 s = base + cum, e = s + pc->len;
            cum += pc->len;
            if (e == pos && pc->src == SRC_APP && pc->start + pc->len == oldAppLen) {
                pc->len += addLen;
                pc->nlKnown = 0;
                node_recalc(n);
                return 1;
            }
            if (s >= pos) break;
        }
        return 0;
    }
    u32 cum = 0;
    for (u32 i = 0; i < n->n; i++) {
        Node* ch = n->ch[i];
        u32 cs = base + cum, ce = cs + ch->bytes;
        cum += ch->bytes;
        if (pos >= cs && pos <= ce) {
            if (extend_rec(ch, pos, oldAppLen, addLen, cs)) {
                node_recalc(n);
                return 1;
            }
            if (pos < ce) break;
        }
    }
    return 0;
}

static void pt_init(PT* pt, const u8* orig, u32 origLen) {
    memset(pt, 0, sizeof(*pt));
    pt->orig = orig;
    pt->origLen = origLen;
    pt->root = node_new();
    pt->root->leaf = 1;
    if (origLen) {
        pt->root->pcs[0].start = 0;
        pt->root->pcs[0].len = origLen;
        pt->root->pcs[0].src = SRC_ORIG;
        pt->root->pcs[0].nlKnown = 0;
        pt->root->n = 1;
        node_recalc(pt->root);
        pt->total = origLen;
    }
}

static void pt_replace(PT* pt, u32 pos, u32 delLen, const u8* ins, u32 insLen) {
    if (delLen) pt_delete(pt, pos, pos + delLen);
    if (insLen) {
        u32 oldApp = pt->appLen;
        u32 start = app_append(pt, ins, insLen);
        if (!extend_rec(pt->root, pos, oldApp, insLen, 0)) {
            Piece np;
            np.start = start; np.len = insLen; np.nl = 0; np.src = SRC_APP; np.nlKnown = 0; np.pad[0] = np.pad[1] = 0;
            pt_insert(pt, pos, np);
        } else {
            pt->total += insLen;
        }
    }
}

static void pt_copy_rec(PT* pt, Node* n, u32 base, u32 start, u32 end, u8* dst, u32* written) {
    u32 nEnd = base + n->bytes;
    if (end <= base || start >= nEnd) return;
    if (n->leaf) {
        u32 cum = 0;
        for (u32 i = 0; i < n->n; i++) {
            Piece* pc = &n->pcs[i];
            u32 s = base + cum, e = s + pc->len;
            cum += pc->len;
            if (e <= start) continue;
            if (s >= end) break;
            u32 a = start > s ? start : s;
            u32 b = end < e ? end : e;
            u32 len = b - a;
            memcpy(dst + *written, piece_ptr(pt, pc) + (a - s), len);
            *written += len;
            if (e >= end) break;
        }
    } else {
        u32 cum = 0;
        for (u32 i = 0; i < n->n; i++) {
            Node* ch = n->ch[i];
            pt_copy_rec(pt, ch, base + cum, start, end, dst, written);
            cum += ch->bytes;
            if (base + cum >= end) break;
        }
    }
}
static void pt_copy(PT* pt, u32 start, u32 len, u8* dst) {
    u32 w = 0;
    if (!len || !pt->root) return;
    pt_copy_rec(pt, pt->root, 0, start, start + len, dst, &w);
}

typedef struct LineScan {
    u32 offset;
    u8* out;
    u32 cap;
    u32 stored;
    u32 lineLen;
    u32 next;
    int found;
} LineScan;

static void line_rec(PT* pt, Node* n, u32 base, LineScan* st) {
    if (st->found) return;
    u32 nEnd = base + n->bytes;
    if (st->offset >= nEnd) return;
    if (n->leaf) {
        u32 cum = 0;
        for (u32 i = 0; i < n->n; i++) {
            Piece* pc = &n->pcs[i];
            u32 s = base + cum, e = s + pc->len;
            cum += pc->len;
            if (e <= st->offset) continue;
            u32 a = st->offset > s ? st->offset : s;
            const u8* p = piece_ptr(pt, pc) + (a - s);
            u32 avail = e - a;
            u32 idx = find_nl(p, avail);
            if (idx < avail) {
                if (st->stored < st->cap) {
                    u32 cp = idx;
                    if (cp > st->cap - st->stored) cp = st->cap - st->stored;
                    memcpy(st->out + st->stored, p, cp);
                    st->stored += cp;
                }
                st->lineLen += idx;
                st->found = 1;
                st->next = a + idx + 1;
                return;
            } else {
                if (st->stored < st->cap) {
                    u32 cp = avail;
                    if (cp > st->cap - st->stored) cp = st->cap - st->stored;
                    memcpy(st->out + st->stored, p, cp);
                    st->stored += cp;
                }
                st->lineLen += avail;
            }
        }
    } else {
        u32 cum = 0;
        for (u32 i = 0; i < n->n; i++) {
            line_rec(pt, n->ch[i], base + cum, st);
            if (st->found) return;
            cum += n->ch[i]->bytes;
        }
    }
}

static void pt_next_line(PT* pt, u32 offset, u8* out, u32 cap, u32* outLen, u32* lineBytes, u32* nextOffset) {
    LineScan st;
    st.offset = offset; st.out = out; st.cap = cap; st.stored = 0; st.lineLen = 0;
    st.next = pt->total; st.found = 0;
    if (pt->root && offset < pt->total) line_rec(pt, pt->root, 0, &st);
    if (outLen) *outLen = st.stored;
    if (lineBytes) *lineBytes = st.lineLen;
    if (nextOffset) *nextOffset = st.next;
}

static u32 count_prefix_rec(PT* pt, Node* n, u32 base, u32 end) {
    u32 nEnd = base + n->bytes;
    if (end <= base) return 0;
    if (end >= nEnd) return node_nl(pt, n);
    u32 sum = 0;
    if (n->leaf) {
        u32 cum = 0;
        for (u32 i = 0; i < n->n; i++) {
            Piece* pc = &n->pcs[i];
            u32 s = base + cum, e = s + pc->len;
            cum += pc->len;
            if (end <= s) break;
            if (end >= e) sum += piece_nl(pt, pc);
            else { sum += count_nl(piece_ptr(pt, pc), end - s); break; }
        }
    } else {
        u32 cum = 0;
        for (u32 i = 0; i < n->n; i++) {
            Node* ch = n->ch[i];
            u32 cs = base + cum, ce = cs + ch->bytes;
            if (end <= cs) break;
            if (end >= ce) sum += node_nl(pt, ch);
            else { sum += count_prefix_rec(pt, ch, cs, end); break; }
            cum += ch->bytes;
        }
    }
    return sum;
}
static u32 pt_nl_prefix(PT* pt, u32 end) {
    if (!pt->root || !end) return 0;
    if (end > pt->total) end = pt->total;
    return count_prefix_rec(pt, pt->root, 0, end);
}
static u32 pt_nl_range(PT* pt, u32 start, u32 end) {
    if (end <= start) return 0;
    return pt_nl_prefix(pt, end) - pt_nl_prefix(pt, start);
}

static int rfind_rec(PT* pt, Node* n, u32 base, u32 before, u32* out) {
    if (!n->bytes || base >= before) return 0;
    if (n->leaf) {
        u32 starts[PT_MAX];
        u32 cum = 0;
        for (u32 i = 0; i < n->n; i++) { starts[i] = base + cum; cum += n->pcs[i].len; }
        for (i32 i = (i32)n->n - 1; i >= 0; i--) {
            Piece* pc = &n->pcs[i];
            u32 s = starts[i];
            if (s >= before) continue;
            u32 localEnd = before - s;
            if (localEnd > pc->len) localEnd = pc->len;
            const u8* p = piece_ptr(pt, pc);
            for (u32 j = localEnd; j > 0; j--) {
                if (p[j - 1] == '\n') { *out = s + j - 1; return 1; }
            }
        }
        return 0;
    } else {
        u32 starts[PT_MAX];
        u32 cum = 0;
        for (u32 i = 0; i < n->n; i++) { starts[i] = base + cum; cum += n->ch[i]->bytes; }
        for (i32 i = (i32)n->n - 1; i >= 0; i--) {
            if (starts[i] >= before) continue;
            if (rfind_rec(pt, n->ch[i], starts[i], before, out)) return 1;
        }
        return 0;
    }
}
static u32 pt_rfind_nl(PT* pt, u32 before) {
    u32 out = 0;
    if (!pt->root) return 0xFFFFFFFFu;
    if (rfind_rec(pt, pt->root, 0, before, &out)) return out;
    return 0xFFFFFFFFu;
}
static u32 pt_line_start(PT* pt, u32 pos) {
    u32 nl = pt_rfind_nl(pt, pos);
    return nl == 0xFFFFFFFFu ? 0 : nl + 1;
}
/* previous line start before current line start; returns 0xFFFFFFFF if already first line */
static u32 pt_prev_line_start(PT* pt, u32 lineStart) {
    if (lineStart == 0) return 0xFFFFFFFFu;
    u32 nl = pt_rfind_nl(pt, lineStart - 1);
    return nl == 0xFFFFFFFFu ? 0 : nl + 1;
}
static u32 pt_line_end(PT* pt, u32 lineStart, u32* nextOut) {
    u8 dummy[1];
    u32 lineBytes = 0, next = pt->total;
    u32 outLen = 0;
    pt_next_line(pt, lineStart, dummy, 0, &outLen, &lineBytes, &next);
    if (nextOut) *nextOut = next;
    u32 end = lineStart + lineBytes;
    if (end > lineStart) {
        u8 last[1];
        pt_copy(pt, end - 1, 1, last);
        if (last[0] == '\r') end--;
    }
    return end;
}

static void pt_free_nodes(Node* n) {
    if (!n) return;
    if (!n->leaf) for (u32 i = 0; i < n->n; i++) pt_free_nodes(n->ch[i]);
    xfree(n);
}
static void pt_free(PT* pt) {
    if (pt->root) pt_free_nodes(pt->root);
    if (pt->app) xfree(pt->app);
    memset(pt, 0, sizeof(*pt));
}

/* ---------------- Tab / undo ---------------- */
#define LINE_BUF 16384
#define WRAP_CHUNKS 512
#define MAX_TABS 512
#define MAX_UNDO 64
#define PATH_CAP 1024
#define TITLE_CAP 300

typedef struct UndoOp {
    u32 pos;
    u32 delLen;
    u32 insLen;
    u8* del;
    u8* ins;
} UndoOp;

typedef struct Tab {
    PT pt;
    const u8* origOwned; /* allocated original buffer, or 0 if mapped/none */
    void* mapBase;
    HANDLE mapHandle;
    HANDLE fileHandle;
    int loaded;
    int dirty;
    int formatted;
    int missing;
    int hasBom;
    u32 caret;
    u32 anchor;
    u32 topOffset;
    u32 topWrapRow;
    u32 hOffsetCol;
    u32 enc;
    u32 newline;
    wchar_t path[PATH_CAP];
    wchar_t title[TITLE_CAP];
    UndoOp undo[MAX_UNDO];
    UndoOp redo[MAX_UNDO];
    int undoCount;
    int redoCount;
    u32 charCache;
    int charCacheValid;
    u32 maxColsCache;
    int maxColsValid;
    u32 wrapRowsCache;
    u32 wrapRowsColsCache;
    int wrapRowsValid;
    u32 wrapTopCache;
    u32 wrapTopColsCache;
    u32 wrapTopOffsetCache;
    u32 wrapTopWrapRowCache;
    int wrapTopValid;
} Tab;

static Tab g_tabs[MAX_TABS];
static int g_tabCount = 0;
static int g_active = 0;
static int g_tabFirst = 0;
static HWND g_hwnd = 0;
static HINSTANCE g_inst = 0;
static int g_dpi = 96;
static int g_width = 0, g_height = 0;
static int g_tabH = 0, g_statusH = 0, g_editorTop = 0, g_editorBottom = 0;
static int g_lineH = 0, g_cw = 0;
static int g_tabW = 0;
static int g_closing = 0;
static int g_needSessionSave = 0;
static int g_haveSavedRect = 0;
static int g_savedX = -1, g_savedY = -1, g_savedW = 0, g_savedH = 0;
static int g_startMaximized = 0;
static wchar_t g_lastDir[PATH_CAP];
#define MAX_CLI_FILES 64
static wchar_t g_cliFiles[MAX_CLI_FILES][PATH_CAP];
static int g_cliCount = 0;

static u32 pt_byte_at(Tab* t, u32 pos);
static int wcs_eq_i(const wchar_t* a, const wchar_t* b);

static void ensure_tab_visible(void);
static void scroll_to_caret(Tab* t);
static int S(int dip);
static int S10(int tenths);
static int ask_save_changes_panel(const wchar_t* tabTitle);
static void open_find(int mode);
static void close_find(void);
static void find_step(int dir);
static void find_enter_key(void);
static void move_line(Tab* t, int dir, int extend);
static void schedule_session_save(void);
static void set_title_basename(Tab* t) {
    if (!t->path[0]) { wcopy(t->title, L"Sem título", TITLE_CAP); return; }
    const wchar_t* base = t->path;
    for (const wchar_t* p = t->path; *p; p++) if (*p == L'\\' || *p == L'/') base = p + 1;
    wcopy(t->title, base, TITLE_CAP);
}

static void tab_clear_undo(Tab* t) {
    for (int i = 0; i < t->undoCount; i++) { xfree(t->undo[i].del); xfree(t->undo[i].ins); }
    for (int i = 0; i < t->redoCount; i++) { xfree(t->redo[i].del); xfree(t->redo[i].ins); }
    t->undoCount = 0; t->redoCount = 0;
}

static void tab_free(Tab* t) {
    tab_clear_undo(t);
    pt_free(&t->pt);
    if (t->origOwned) xfree((void*)t->origOwned);
    if (t->mapBase) UnmapViewOfFile(t->mapBase);
    if (t->mapHandle) CloseHandle(t->mapHandle);
    if (t->fileHandle && t->fileHandle != INVALID_HANDLE_VALUE) CloseHandle(t->fileHandle);
    memset(t, 0, sizeof(*t));
}

static void tab_init_blank(Tab* t) {
    memset(t, 0, sizeof(*t));
    t->loaded = 1;
    t->enc = 5;
    t->newline = 1;
    wcopy(t->title, L"Sem título", TITLE_CAP);
    pt_init(&t->pt, 0, 0);
}

static void detect_file_props(Tab* t) {
    u32 n = t->pt.origLen;
    const u8* p = t->pt.orig;
    u32 lim = n < 65536 ? n : 65536;
    u32 i = 0;
    while (i < lim) {
        if (p[i] == '\r') {
            if (i + 1 < n && p[i + 1] == '\n') { t->newline = 1; return; }
            t->newline = 2; return;
        }
        if (p[i] == '\n') { t->newline = 3; return; }
        i++;
    }
    t->newline = 1;
}

static int utf8_valid(const u8* p, u32 n) {
    u32 i = 0;
    while (i < n) {
        u8 c = p[i];
        if (c < 0x80) { i++; continue; }
        u32 need;
        if ((c & 0xE0) == 0xC0) need = 1;
        else if ((c & 0xF0) == 0xE0) need = 2;
        else if ((c & 0xF8) == 0xF0) need = 3;
        else return 0;
        if (i + need >= n) return 0;
        for (u32 k = 1; k <= need; k++) if ((p[i + k] & 0xC0) != 0x80) return 0;
        i += need + 1;
    }
    return 1;
}

static u8* utf16_to_utf8_alloc(const u8* p, u32 bytes, int bigEndian, u32* outLen) {
    u32 wc = bytes / 2;
    if (wc == 0) { *outLen = 0; return 0; }
    wchar_t* tmp = (wchar_t*)xalloc((size_t)wc * sizeof(wchar_t));
    for (u32 i = 0; i < wc; i++) {
        if (bigEndian) tmp[i] = (wchar_t)(((u32)p[i * 2] << 8) | p[i * 2 + 1]);
        else tmp[i] = (wchar_t)(p[i * 2] | ((u32)p[i * 2 + 1] << 8));
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, tmp, (int)wc, 0, 0, 0, 0);
    u8* out = 0;
    if (n > 0) {
        out = (u8*)xalloc((size_t)n);
        WideCharToMultiByte(CP_UTF8, 0, tmp, (int)wc, (char*)out, n, 0, 0);
    }
    xfree(tmp);
    *outLen = n > 0 ? (u32)n : 0;
    return out;
}

static u8* ansi_to_utf8_alloc(const u8* p, u32 bytes, u32* outLen) {
    int wc = MultiByteToWideChar(CP_ACP, 0, (const char*)p, (int)bytes, 0, 0);
    if (wc <= 0) { *outLen = 0; return 0; }
    wchar_t* tmp = (wchar_t*)xalloc((size_t)wc * sizeof(wchar_t));
    MultiByteToWideChar(CP_ACP, 0, (const char*)p, (int)bytes, tmp, wc);
    int n = WideCharToMultiByte(CP_UTF8, 0, tmp, wc, 0, 0, 0, 0);
    u8* out = 0;
    if (n > 0) {
        out = (u8*)xalloc((size_t)n);
        WideCharToMultiByte(CP_UTF8, 0, tmp, wc, (char*)out, n, 0, 0);
    }
    xfree(tmp);
    *outLen = n > 0 ? (u32)n : 0;
    return out;
}

static const wchar_t* enc_label(u32 enc) {
    switch (enc) {
    case 1: return L"ANSI";
    case 2: return L"UTF-16 LE";
    case 3: return L"UTF-16 BE";
    case 4: return L"UTF-8 BOM";
    default: return L"UTF-8";
    }
}

static int load_tab_file(Tab* t) {
    if (t->loaded) return 1;
    t->loaded = 1;
    if (!t->path[0]) { pt_init(&t->pt, 0, 0); return 1; }
    HANDLE h = CreateFileW(t->path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) {
        t->missing = 1;
        pt_init(&t->pt, 0, 0);
        return 0;
    }
    LARGE_INTEGER li;
    if (!GetFileSizeEx(h, &li) || li.QuadPart > 0x7FFFFFFFll) { CloseHandle(h); t->missing = 1; pt_init(&t->pt, 0, 0); return 0; }
    u32 size = (u32)li.QuadPart;
    if (size >= 2u * 1024u * 1024u) {
        HANDLE map = CreateFileMappingW(h, 0, PAGE_READONLY, 0, 0, 0);
        if (map) {
            u8* p = (u8*)MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0);
            if (p) {
                if (size >= 2 && p[0] == 0xFF && p[1] == 0xFE) {
                    u32 ul = 0;
                    u8* u8b = utf16_to_utf8_alloc(p + 2, size - 2, 0, &ul);
                    UnmapViewOfFile(p); CloseHandle(map); CloseHandle(h);
                    t->origOwned = u8b; t->enc = 2;
                    pt_init(&t->pt, u8b, ul);
                    detect_file_props(t);
                    return 1;
                }
                if (size >= 2 && p[0] == 0xFE && p[1] == 0xFF) {
                    u32 ul = 0;
                    u8* u8b = utf16_to_utf8_alloc(p + 2, size - 2, 1, &ul);
                    UnmapViewOfFile(p); CloseHandle(map); CloseHandle(h);
                    t->origOwned = u8b; t->enc = 3;
                    pt_init(&t->pt, u8b, ul);
                    detect_file_props(t);
                    return 1;
                }
                u32 off = 0;
                if (size >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) off = 3;
                else if (size && !utf8_valid(p, size)) {
                    u32 ul = 0;
                    u8* u8b = ansi_to_utf8_alloc(p, size, &ul);
                    UnmapViewOfFile(p); CloseHandle(map); CloseHandle(h);
                    t->origOwned = u8b; t->enc = 1;
                    pt_init(&t->pt, u8b, ul);
                    detect_file_props(t);
                    return 1;
                }
                t->mapHandle = map;
                t->mapBase = p;
                t->fileHandle = h;
                t->enc = off ? 4 : 5;
                pt_init(&t->pt, p + off, size - off);
                detect_file_props(t);
                return 1;
            }
            CloseHandle(map);
        }
    }
    u8* buf = (u8*)xalloc(size ? size : 1);
    DWORD got = 0;
    if (size) ReadFile(h, buf, size, &got, 0);
    CloseHandle(h);
    if (got >= 2 && buf[0] == 0xFF && buf[1] == 0xFE) {
        u32 ul = 0;
        u8* u8b = utf16_to_utf8_alloc(buf + 2, got - 2, 0, &ul);
        xfree(buf);
        t->origOwned = u8b; t->enc = 2;
        pt_init(&t->pt, u8b, ul);
        detect_file_props(t);
        return 1;
    }
    if (got >= 2 && buf[0] == 0xFE && buf[1] == 0xFF) {
        u32 ul = 0;
        u8* u8b = utf16_to_utf8_alloc(buf + 2, got - 2, 1, &ul);
        xfree(buf);
        t->origOwned = u8b; t->enc = 3;
        pt_init(&t->pt, u8b, ul);
        detect_file_props(t);
        return 1;
    }
    u32 off = 0;
    if (got >= 3 && buf[0] == 0xEF && buf[1] == 0xBB && buf[2] == 0xBF) { off = 3; t->enc = 4; }
    else if (got && !utf8_valid(buf, got)) {
        u32 ul = 0;
        u8* u8b = ansi_to_utf8_alloc(buf, got, &ul);
        xfree(buf);
        t->origOwned = u8b; t->enc = 1;
        pt_init(&t->pt, u8b, ul);
        detect_file_props(t);
        return 1;
    } else t->enc = 5;
    t->origOwned = buf;
    pt_init(&t->pt, buf + off, got - off);
    detect_file_props(t);
    return 1;
}

static void ensure_active_loaded(void) {
    if (g_tabCount <= 0) return;
    if (g_active < 0) g_active = 0;
    if (g_active >= g_tabCount) g_active = g_tabCount - 1;
    Tab* t = &g_tabs[g_active];
    if (!t->loaded) {
        load_tab_file(t);
        t->topOffset = 0;
        t->topWrapRow = 0;
        t->hOffsetCol = 0;
        if (t->caret > t->pt.total) t->caret = t->pt.total;
        if (t->anchor > t->pt.total) t->anchor = t->pt.total;
    }
}

static void update_window_title(void) {
    if (!g_hwnd) return;
    if (g_tabCount <= 0) { SetWindowTextW(g_hwnd, L"Notepad"); return; }
    Tab* t = &g_tabs[g_active];
    wchar_t buf[TITLE_CAP + 32];
    int i = 0;
    if (t->dirty) { buf[i++] = L'*'; }
    for (const wchar_t* p = t->title; *p && i < TITLE_CAP; p++) buf[i++] = *p;
    const wchar_t* suffix = L" - Bloco de notas";
    for (const wchar_t* p = suffix; *p && i < (int)(TITLE_CAP + 30); p++) buf[i++] = *p;
    buf[i] = 0;
    SetWindowTextW(g_hwnd, buf);
}

static int g_focused = 0;
static int g_caretOn = 1;

static void redraw(void) {
    g_caretOn = 1;
    if (g_hwnd) InvalidateRect(g_hwnd, 0, FALSE);
}

/* ---------------- undo / edits ---------------- */
static void push_undo(Tab* t, u32 pos, const u8* del, u32 delLen, const u8* ins, u32 insLen, int coalesce) {
    if (coalesce && t->undoCount > 0) {
        UndoOp* last = &t->undo[t->undoCount - 1];
        if (last->delLen == 0 && last->insLen > 0 && last->pos + last->insLen == pos && delLen == 0 && insLen > 0) {
            last->ins = (u8*)xrealloc(last->ins, last->insLen + insLen);
            memcpy(last->ins + last->insLen, ins, insLen);
            last->insLen += insLen;
            for (int i = 0; i < t->redoCount; i++) { xfree(t->redo[i].del); xfree(t->redo[i].ins); }
            t->redoCount = 0;
            return;
        }
    }
    for (int i = 0; i < t->redoCount; i++) { xfree(t->redo[i].del); xfree(t->redo[i].ins); }
    t->redoCount = 0;
    if (t->undoCount >= MAX_UNDO) {
        xfree(t->undo[0].del); xfree(t->undo[0].ins);
        for (int i = 1; i < MAX_UNDO; i++) t->undo[i - 1] = t->undo[i];
        t->undoCount--;
    }
    UndoOp* op = &t->undo[t->undoCount++];
    op->pos = pos; op->delLen = delLen; op->insLen = insLen;
    op->del = 0; op->ins = 0;
    if (delLen) { op->del = (u8*)xalloc(delLen); memcpy(op->del, del, delLen); }
    if (insLen) { op->ins = (u8*)xalloc(insLen); memcpy(op->ins, ins, insLen); }
}

static void tab_edit(Tab* t, u32 pos, u32 delLen, const u8* ins, u32 insLen, int coalesce) {
    u8* del = 0;
    if (delLen) {
        del = (u8*)xalloc(delLen);
        pt_copy(&t->pt, pos, delLen, del);
    }
    push_undo(t, pos, del, delLen, ins, insLen, coalesce);
    if (del) xfree(del);
    pt_replace(&t->pt, pos, delLen, ins, insLen);
    t->caret = pos + insLen;
    t->anchor = t->caret;
    t->dirty = 1;
    t->charCacheValid = 0;
    t->maxColsValid = 0;
    t->wrapRowsValid = 0;
    t->wrapTopValid = 0;
    schedule_session_save();
    update_window_title();
}

static void delete_selection(Tab* t) {
    u32 a = t->anchor, c = t->caret;
    if (a == c) return;
    if (a > c) { u32 tmp = a; a = c; c = tmp; }
    if (c > t->pt.total) c = t->pt.total;
    if (a > t->pt.total) a = t->pt.total;
    tab_edit(t, a, c - a, 0, 0, 0);
}

static void tab_undo(Tab* t) {
    if (!t->undoCount) return;
    UndoOp op = t->undo[--t->undoCount];
    pt_replace(&t->pt, op.pos, op.insLen, op.del, op.delLen);
    t->caret = op.pos + op.delLen;
    t->anchor = t->caret;
    t->dirty = 1;
    t->charCacheValid = 0;
    t->maxColsValid = 0;
    t->wrapRowsValid = 0;
    t->wrapTopValid = 0;
    schedule_session_save();
    if (t->redoCount >= MAX_UNDO) { xfree(t->redo[0].del); xfree(t->redo[0].ins); for (int i = 1; i < MAX_UNDO; i++) t->redo[i - 1] = t->redo[i]; t->redoCount--; }
    t->redo[t->redoCount++] = op;
    update_window_title();
}
static void tab_redo(Tab* t) {
    if (!t->redoCount) return;
    UndoOp op = t->redo[--t->redoCount];
    pt_replace(&t->pt, op.pos, op.delLen, op.ins, op.insLen);
    t->caret = op.pos + op.insLen;
    t->anchor = t->caret;
    t->dirty = 1;
    t->charCacheValid = 0;
    t->maxColsValid = 0;
    t->wrapRowsValid = 0;
    t->wrapTopValid = 0;
    schedule_session_save();
    if (t->undoCount >= MAX_UNDO) { xfree(t->undo[0].del); xfree(t->undo[0].ins); for (int i = 1; i < MAX_UNDO; i++) t->undo[i - 1] = t->undo[i]; t->undoCount--; }
    t->undo[t->undoCount++] = op;
    update_window_title();
}

/* ---------------- glyph atlas / DIB renderer ---------------- */
#define PX(r,g,b) (((u32)(r) << 16) | ((u32)(g) << 8) | (u32)(b))

typedef struct Gfx {
    HDC memDC;
    HBITMAP bmp;
    HGDIOBJ oldBmp;
    u32* bits;
    int bw, bh;
    HFONT font;
    HFONT ui12;
    HFONT ui14;
    HFONT ui14semi;
    HFONT ui14italic;
    HFONT ui16semi;
    HFONT ui16;
    HFONT ui18semi;
    HFONT ui20semi;
    HFONT ui12bold;
    HICON icon20;
    HDC atlasDC;
    u8* alpha; /* 95 * cw * ch */
    int cw;
    int ch;
    int lineH;
    int glyphTop;
    int caretH;
    HDC scratchDC;
} Gfx;
static Gfx gfx;
static int g_titleH = 0, g_menuY = 0, g_menuH = 0, g_findH = 0;
static int g_editorLeft = 0, g_editorRight = 0;
static int g_sbActive = 0, g_sbVis = 0;
static int g_sbTrackX = 0, g_sbTrackY = 0, g_sbTrackW = 0;
static int g_sbThumbY = 0, g_sbThumbH = 0;
static int g_sbHover = 0, g_sbDragging = 0, g_sbDragOff = 0;
static int g_tabDragIdx = -1, g_tabDragStartX = 0;
static u32 g_sbTotalRows = 0, g_sbTopRow = 0;
static int g_hsActive = 0, g_hsVisCols = 0;
static int g_hsTrackX = 0, g_hsTrackY = 0, g_hsTrackW = 0, g_hsTrackH = 0;
static int g_hsThumbX = 0, g_hsThumbW = 0;
static int g_hsHover = 0, g_hsDragging = 0, g_hsDragOff = 0;
static u32 g_hsTotalCols = 0, g_hsLeftCol = 0;
static int g_statusTop = 0;
static int g_ox = 0, g_contentW = 0, g_contentH = 0, g_margin = 0;
static int g_tabOffPx = 0;
static HFONT g_editorFont = 0;
static int g_zoom = 100;
static int g_menuOpen = 0;
static int g_menuHover = -1;
static int g_dragging = 0;
static int g_dragX = 0, g_dragY = 0;
static DWORD g_lastDblTime = 0;
static int g_lastDblX = 0, g_lastDblY = 0;
static int g_wordWrap = 0;
static int g_showStatus = 1;
static int g_dlgActive = 0;
static int g_dlgResult = 0;
static int g_dlgHover = -1;
static int g_dlgFocus = 0;
static wchar_t g_dlgName[TITLE_CAP];
static int g_findMode = 0; /* 0 none, 1 find, 2 replace */
static int g_findFocus = 0; /* 0 find field, 1 replace field */
static int g_findMatchCase = 0;
static int g_findHover = -1;
static wchar_t g_findText[256];
static wchar_t g_replaceText[256];
static int g_findLen = 0;
static int g_replaceLen = 0;
static int g_findCursor = 0;
static int g_replaceCursor = 0;
static int g_findAnchor = 0;
static int g_replaceAnchor = 0;
#define FIELD_UNDO_CAP 32
typedef struct FieldSnap {
    wchar_t text[256];
    int len, cur, anc;
} FieldSnap;
static FieldSnap g_fldUndo[2][FIELD_UNDO_CAP];
static FieldSnap g_fldRedo[2][FIELD_UNDO_CAP];
static int g_fldUndoCount[2] = {0, 0};
static int g_fldRedoCount[2] = {0, 0};
static int g_fieldDragging = 0;
static int g_fieldDragWhich = 0;
static int g_skipFindCtrlChar = 0;
typedef HANDLE HDROP;
typedef UINT (WINAPI *PDragQueryFileW)(HDROP, UINT, LPWSTR, UINT);
typedef VOID (WINAPI *PDragFinish)(HDROP);
typedef VOID (WINAPI *PDragAcceptFiles)(HWND, BOOL);
static PDragQueryFileW pDragQueryFileW = 0;
static PDragFinish pDragFinish = 0;
static PDragAcceptFiles pDragAcceptFiles = 0;

static u32 blend_pixel(u32 fg, u32 bg, u32 a) {
    if (a == 255) return fg;
    if (a == 0) return bg;
    u32 rb = (fg & 0xFF) * a + (bg & 0xFF) * (255 - a);
    u32 gb = ((fg >> 8) & 0xFF) * a + ((bg >> 8) & 0xFF) * (255 - a);
    u32 bb = ((fg >> 16) & 0xFF) * a + ((bg >> 16) & 0xFF) * (255 - a);
    rb = (rb + (rb >> 8) + 128) >> 8;
    gb = (gb + (gb >> 8) + 128) >> 8;
    bb = (bb + (bb >> 8) + 128) >> 8;
    return (rb & 0xFF) | ((gb & 0xFF) << 8) | ((bb & 0xFF) << 16);
}

static void gfx_init(void) {
    memset(&gfx, 0, sizeof(gfx));
    int fh = -MulDiv(11, g_dpi, 72);
    int h12 = -MulDiv(12, g_dpi, 96);
    int h14 = -MulDiv(14, g_dpi, 96);
    gfx.scratchDC = CreateCompatibleDC(0);
    gfx.font = CreateFontW(fh, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
    g_editorFont = gfx.font;
    gfx.ui12 = CreateFontW(h12, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI Variable Text");
    gfx.ui14 = CreateFontW(h14, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI Variable Text");
    gfx.ui14semi = CreateFontW(h14, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI Variable Text Semibold");
    gfx.ui14italic = CreateFontW(h14, 0, 0, 0, FW_NORMAL, 1, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI Variable Text");
    gfx.ui16semi = CreateFontW(-MulDiv(16, g_dpi, 96), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI Variable Text Semibold");
    gfx.ui16 = CreateFontW(-MulDiv(16, g_dpi, 96), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI Variable Text");
    gfx.ui18semi = CreateFontW(-MulDiv(18, g_dpi, 96), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI Variable Text Semibold");
    gfx.ui20semi = CreateFontW(-MulDiv(20, g_dpi, 96), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI Variable Text Semibold");
    gfx.ui12bold = CreateFontW(h12, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI Variable Text");
    gfx.icon20 = (HICON)LoadImageW(g_inst, MAKEINTRESOURCEW(1), IMAGE_ICON, MulDiv(16, g_dpi, 96), MulDiv(16, g_dpi, 96), LR_DEFAULTCOLOR);
    HGDIOBJ old = SelectObject(gfx.scratchDC, gfx.font);
    TEXTMETRICW tm;
    GetTextMetricsW(gfx.scratchDC, &tm);
    SIZE sz;
    GetTextExtentPoint32W(gfx.scratchDC, L"M", 1, &sz);
    gfx.cw = sz.cx; if (gfx.cw < 1) gfx.cw = 1;
    gfx.ch = tm.tmHeight + MulDiv(3, g_dpi, 96);
    if (gfx.ch < tm.tmHeight) gfx.ch = tm.tmHeight;
    gfx.glyphTop = (gfx.ch - tm.tmHeight) / 2;
    gfx.caretH = tm.tmHeight;
    gfx.lineH = gfx.ch;
    g_cw = gfx.cw; g_lineH = gfx.ch;
    SelectObject(gfx.scratchDC, old);

    /* render ASCII atlas on black 32-bit DIB */
    int aw = gfx.cw * 95, ah = gfx.ch;
    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = aw; bi.bmiHeader.biHeight = -ah;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    gfx.atlasDC = CreateCompatibleDC(0);
    void* abits = 0;
    HBITMAP abmp = CreateDIBSection(gfx.atlasDC, &bi, DIB_RGB_COLORS, &abits, 0, 0);
    HGDIOBJ aold = SelectObject(gfx.atlasDC, abmp);
    HGDIOBJ afont = SelectObject(gfx.atlasDC, gfx.font);
    SetBkMode(gfx.atlasDC, TRANSPARENT);
    SetTextColor(gfx.atlasDC, RGB(255, 255, 255));
    memset(abits, 0, (size_t)aw * ah * 4);
    for (int i = 0; i < 95; i++) {
        wchar_t ch = (wchar_t)(32 + i);
        TextOutW(gfx.atlasDC, i * gfx.cw, gfx.glyphTop, &ch, 1);
    }
    GdiFlush();
    gfx.alpha = (u8*)xalloc((size_t)95 * gfx.cw * gfx.ch);
    u32* ap = (u32*)abits;
    for (int i = 0; i < 95; i++) {
        for (int y = 0; y < gfx.ch; y++) {
            for (int x = 0; x < gfx.cw; x++) {
                u32 v = ap[y * aw + i * gfx.cw + x];
                u32 r = v & 0xFF, g = (v >> 8) & 0xFF, b = (v >> 16) & 0xFF;
                u32 lum = (r * 77 + g * 150 + b * 29) >> 8;
                gfx.alpha[((size_t)i * gfx.cw + x) * gfx.ch + y] = (u8)lum;
            }
        }
    }
    SelectObject(gfx.atlasDC, afont);
    SelectObject(gfx.atlasDC, aold);
    DeleteObject(abmp);
    DeleteDC(gfx.atlasDC);
    gfx.atlasDC = 0;
    gfx.memDC = CreateCompatibleDC(0);
}

static void gfx_cleanup(void) {
    if (gfx.bmp && gfx.memDC) SelectObject(gfx.memDC, gfx.oldBmp);
    if (gfx.bmp) DeleteObject(gfx.bmp);
    if (gfx.memDC) DeleteDC(gfx.memDC);
    if (gfx.scratchDC) DeleteDC(gfx.scratchDC);
    if (gfx.font) DeleteObject(gfx.font);
    if (gfx.ui12) DeleteObject(gfx.ui12);
    if (gfx.ui14) DeleteObject(gfx.ui14);
    if (gfx.ui14semi) DeleteObject(gfx.ui14semi);
    if (gfx.ui14italic) DeleteObject(gfx.ui14italic);
    if (gfx.ui16semi) DeleteObject(gfx.ui16semi);
    if (gfx.ui16) DeleteObject(gfx.ui16);
    if (gfx.ui18semi) DeleteObject(gfx.ui18semi);
    if (gfx.ui20semi) DeleteObject(gfx.ui20semi);
    if (gfx.ui12bold) DeleteObject(gfx.ui12bold);
    if (gfx.icon20) DestroyIcon(gfx.icon20);
    if (gfx.alpha) xfree(gfx.alpha);
    memset(&gfx, 0, sizeof(gfx));
    g_editorFont = 0;
}

static void rebuild_editor_font(void) {
    int fh = -MulDiv(11 * g_zoom, g_dpi, 7200);
    if (fh > -4) fh = -4;
    HFONT nf = CreateFontW(fh, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
    if (!nf) return;
    HGDIOBJ old = SelectObject(gfx.scratchDC, nf);
    TEXTMETRICW tm;
    GetTextMetricsW(gfx.scratchDC, &tm);
    SIZE sz;
    GetTextExtentPoint32W(gfx.scratchDC, L"M", 1, &sz);
    int cw = sz.cx; if (cw < 1) cw = 1;
    int lead = MulDiv(3 * g_zoom, g_dpi, 9600);
    int ch = tm.tmHeight + lead;
    if (ch < tm.tmHeight) ch = tm.tmHeight;
    int glyphTop = (ch - tm.tmHeight) / 2;
    SelectObject(gfx.scratchDC, old);

    int aw = cw * 95, ah = ch;
    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = aw; bi.bmiHeader.biHeight = -ah;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    HDC adc = CreateCompatibleDC(0);
    void* abits = 0;
    HBITMAP abmp = CreateDIBSection(adc, &bi, DIB_RGB_COLORS, &abits, 0, 0);
    HGDIOBJ aold = SelectObject(adc, abmp);
    HGDIOBJ afont = SelectObject(adc, nf);
    SetBkMode(adc, TRANSPARENT);
    SetTextColor(adc, RGB(255, 255, 255));
    memset(abits, 0, (size_t)aw * ah * 4);
    for (int i = 0; i < 95; i++) {
        wchar_t chw = (wchar_t)(32 + i);
        TextOutW(adc, i * cw, glyphTop, &chw, 1);
    }
    GdiFlush();
    u8* na = (u8*)xalloc((size_t)95 * cw * ch);
    u32* ap = (u32*)abits;
    for (int i = 0; i < 95; i++) {
        for (int y = 0; y < ch; y++) {
            for (int x = 0; x < cw; x++) {
                u32 v = ap[y * aw + i * cw + x];
                u32 r = v & 0xFF, g = (v >> 8) & 0xFF, b = (v >> 16) & 0xFF;
                na[((size_t)i * cw + x) * ch + y] = (u8)((r * 77 + g * 150 + b * 29) >> 8);
            }
        }
    }
    SelectObject(adc, afont); SelectObject(adc, aold);
    DeleteObject(abmp); DeleteDC(adc);
    if (gfx.alpha) xfree(gfx.alpha);
    HFONT oldf = gfx.font;
    gfx.alpha = na; gfx.font = nf; g_editorFont = nf;
    gfx.cw = cw; gfx.ch = ch; gfx.lineH = ch; gfx.glyphTop = glyphTop; gfx.caretH = tm.tmHeight;
    g_cw = cw; g_lineH = ch;
    if (oldf) DeleteObject(oldf);
}

static void set_zoom(int z) {
    if (z < 50) z = 50;
    if (z > 300) z = 300;
    if (z == g_zoom) return;
    g_zoom = z;
    rebuild_editor_font();
    if (g_tabCount > 0) scroll_to_caret(&g_tabs[g_active]);
    schedule_session_save();
    redraw();
}

static void gfx_resize(int w, int h) {
    if (w < 1) w = 1; if (h < 1) h = 1;
    if (gfx.bits && gfx.bw == w && gfx.bh == h) return;
    if (gfx.bmp) {
        SelectObject(gfx.memDC, gfx.oldBmp);
        DeleteObject(gfx.bmp);
        gfx.bmp = 0;
    }
    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void* bits = 0;
    gfx.bmp = CreateDIBSection(gfx.memDC, &bi, DIB_RGB_COLORS, &bits, 0, 0);
    gfx.oldBmp = SelectObject(gfx.memDC, gfx.bmp);
    gfx.bits = (u32*)bits;
    gfx.bw = w; gfx.bh = h;
}

static void fill_rect(int x, int y, int w, int h, u32 color) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > gfx.bw) w = gfx.bw - x;
    if (y + h > gfx.bh) h = gfx.bh - y;
    if (w <= 0 || h <= 0) return;
    for (int j = 0; j < h; j++) {
        u32* p = gfx.bits + (y + j) * gfx.bw + x;
        for (int i = 0; i < w; i++) p[i] = color;
    }
}

static void draw_glyph_ascii(int x, int y, u8 c, u32 fg, u32 bg) {
    int gi = c - 32;
    if (gi < 0 || gi >= 95) return;
    const u8* ga = gfx.alpha + (size_t)gi * gfx.cw * gfx.ch;
    for (int j = 0; j < gfx.ch; j++) {
        int yy = y + j;
        if (yy < 0 || yy >= gfx.bh) continue;
        u32* row = gfx.bits + yy * gfx.bw;
        for (int i = 0; i < gfx.cw; i++) {
            int xx = x + i;
            if (xx < 0 || xx >= gfx.bw) continue;
            u8 a = ga[i * gfx.ch + j];
            if (a) row[xx] = blend_pixel(fg, bg, a);
        }
    }
}

/* draw UTF-8 text (assumes tabs already expanded) */
static int draw_text_range(int x, int y, const u8* s, u32 len, u32 fg, u32 bg, int clipLeft, int clipRight) {
    u32 i = 0;
    while (i < len) {
        if (clipRight && x >= clipRight) break;
        int visible = (clipLeft == -1000000 || x + g_cw > clipLeft);
        u8 c = s[i];
        if (c < 0x80) {
            if (visible && c >= 32 && c < 127) draw_glyph_ascii(x, y, c, fg, bg);
            x += g_cw;
            i++;
        } else {
            const u8* next = 0; u32 cp = 0;
            utf8_decode(s + i, len - i, &next, &cp);
            i = (u32)(next - s);
            wchar_t wb[2]; int wc = 1;
            if (cp <= 0xFFFF) wb[0] = (wchar_t)cp;
            else { cp -= 0x10000; wb[0] = (wchar_t)(0xD800 + (cp >> 10)); wb[1] = (wchar_t)(0xDC00 + (cp & 0x3FF)); wc = 2; }
            if (visible) {
                SetBkMode(gfx.memDC, TRANSPARENT);
                SetTextColor(gfx.memDC, RGB((fg >> 16) & 0xFF, (fg >> 8) & 0xFF, fg & 0xFF));
                HGDIOBJ oldf = SelectObject(gfx.memDC, gfx.font);
                ExtTextOutW(gfx.memDC, x, y + gfx.glyphTop, 0, 0, wb, wc, 0);
                SelectObject(gfx.memDC, oldf);
            }
            x += g_cw;
        }
    }
    return x;
}
static int draw_text(int x, int y, const u8* s, u32 len, u32 fg, u32 bg, int clipRight) {
    return draw_text_range(x, y, s, len, fg, bg, -1000000, clipRight);
}

static void draw_text_ascii(int x, int y, const char* s, u32 fg, u32 bg, int clipRight) {
    draw_text(x, y, (const u8*)s, slen(s), fg, bg, clipRight);
}
static void draw_text_ascii_n(int x, int y, const char* s, int n, u32 fg, u32 bg, int clipRight) {
    if (n > 0) draw_text(x, y, (const u8*)s, (u32)n, fg, bg, clipRight);
}

static COLORREF cref(u32 c) { return RGB((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF); }

static int gdi_text_w(HFONT font, int x, int y, const wchar_t* s, int len, u32 fg, int clipL, int clipT, int clipR, int clipB) {
    HGDIOBJ old = SelectObject(gfx.memDC, font);
    SetBkMode(gfx.memDC, TRANSPARENT);
    SetTextColor(gfx.memDC, cref(fg));
    RECT rc; rc.left = clipL; rc.top = clipT; rc.right = clipR; rc.bottom = clipB;
    ExtTextOutW(gfx.memDC, x, y, ETO_CLIPPED, &rc, s, (UINT)len, 0);
    SelectObject(gfx.memDC, old);
    return x;
}
static int gdi_text(HFONT font, int x, int y, const wchar_t* s, u32 fg, int clipL, int clipT, int clipR, int clipB) {
    return gdi_text_w(font, x, y, s, (int)wlen(s), fg, clipL, clipT, clipR, clipB);
}

static int isqrt_small(int v) {
    if (v <= 0) return 0;
    int r = 0;
    while ((r + 1) * (r + 1) <= v) r++;
    return r;
}
static void fill_round_top(int x, int y, int w, int h, int r, u32 col) {
    if (r * 2 > w) r = w / 2;
    if (r > h) r = h;
    for (int j = 0; j < h; j++) {
        int inset = 0;
        if (j < r) {
            int dy = r - j;
            int rem = isqrt_small(r * r - dy * dy);
            inset = r - rem;
        }
        fill_rect(x + inset, y + j, w - 2 * inset, 1, col);
    }
}
static void fill_circle(int cx, int cy, int r, u32 col) {
    for (int dy = -r; dy <= r; dy++) {
        int dx = isqrt_small(r * r - dy * dy);
        fill_rect(cx - dx, cy + dy, 2 * dx + 1, 1, col);
    }
}
static void draw_triangle(int x, int y, int w, int h, int right, u32 col) {
    int mid = h / 2;
    for (int j = 0; j < h; j++) {
        int d = j < mid ? j : h - 1 - j;
        int rowW = w - (w * d) / (mid > 0 ? mid : 1);
        if (rowW < 2) rowW = 2;
        if (right) fill_rect(x, y + j, rowW, 1, col);
        else fill_rect(x + w - rowW, y + j, rowW, 1, col);
    }
}

/* ---------------- file I/O, dialogs, clipboard ---------------- */
typedef BOOL (WINAPI *PGetOpenFileNameW)(LPOPENFILENAMEW);
typedef BOOL (WINAPI *PGetSaveFileNameW)(LPOPENFILENAMEW);
typedef BOOL (WINAPI *PPrintDlgW)(LPPRINTDLGW);
static HMODULE g_comdlg = 0;
static PGetOpenFileNameW pGetOpen = 0;
static PGetSaveFileNameW pGetSave = 0;
static PPrintDlgW pPrintDlg = 0;
static void ensure_shell32(void) {
    if (!pDragAcceptFiles) {
        HMODULE sh = LoadLibraryW(L"shell32.dll");
        if (sh) {
            pDragAcceptFiles = (PDragAcceptFiles)(void*)GetProcAddress(sh, "DragAcceptFiles");
            pDragQueryFileW = (PDragQueryFileW)(void*)GetProcAddress(sh, "DragQueryFileW");
            pDragFinish = (PDragFinish)(void*)GetProcAddress(sh, "DragFinish");
        }
    }
}

static void ensure_comdlg(void) {
    if (!g_comdlg) {
        g_comdlg = LoadLibraryW(L"comdlg32.dll");
        if (g_comdlg) {
            pGetOpen = (PGetOpenFileNameW)(void*)GetProcAddress(g_comdlg, "GetOpenFileNameW");
            pGetSave = (PGetSaveFileNameW)(void*)GetProcAddress(g_comdlg, "GetSaveFileNameW");
            pPrintDlg = (PPrintDlgW)(void*)GetProcAddress(g_comdlg, "PrintDlgW");
        }
    }
}

static void update_last_dir(const wchar_t* path) {
    const wchar_t* slash = 0;
    for (const wchar_t* p = path; *p; p++) if (*p == L'\\' || *p == L'/') slash = p;
    if (!slash) return;
    u32 len = (u32)(slash - path);
    if (len == 2 && path[1] == L':') len = 3;
    if (len >= PATH_CAP) len = PATH_CAP - 1;
    for (u32 i = 0; i < len; i++) g_lastDir[i] = path[i];
    g_lastDir[len] = 0;
}

static int write_all(HANDLE h, const void* data, u32 len) {
    const u8* p = (const u8*)data;
    while (len) {
        DWORD chunk = len > 0x40000000u ? 0x40000000u : len;
        DWORD w = 0;
        if (!WriteFile(h, p, chunk, &w, 0)) return 0;
        p += chunk; len -= chunk;
    }
    return 1;
}

static int write_file_all(const wchar_t* path, Tab* t) {
    u32 total = t->pt.total;
    u8* utf8 = (u8*)xalloc(total ? total : 1);
    if (total) pt_copy(&t->pt, 0, total, utf8);
    if (t->mapBase) {
        UnmapViewOfFile(t->mapBase);
        t->mapBase = 0;
        if (t->mapHandle) { CloseHandle(t->mapHandle); t->mapHandle = 0; }
        if (t->fileHandle && t->fileHandle != INVALID_HANDLE_VALUE) { CloseHandle(t->fileHandle); t->fileHandle = 0; }
        u8* nb = (u8*)xalloc(total ? total : 1);
        if (total) memcpy(nb, utf8, total);
        pt_free(&t->pt);
        t->origOwned = nb;
        pt_init(&t->pt, nb, total);
    }
    HANDLE h = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) { xfree(utf8); return 0; }
    int ok = 1;
    if (t->enc == 2 || t->enc == 3) {
        int wc = MultiByteToWideChar(CP_UTF8, 0, (char*)utf8, (int)total, 0, 0);
        wchar_t* ws = (wchar_t*)xalloc((size_t)(wc > 0 ? wc : 1) * 2);
        if (wc > 0) MultiByteToWideChar(CP_UTF8, 0, (char*)utf8, (int)total, ws, wc);
        u8 bom[2];
        if (t->enc == 2) { bom[0] = 0xFF; bom[1] = 0xFE; }
        else { bom[0] = 0xFE; bom[1] = 0xFF; }
        ok = write_all(h, bom, 2);
        if (ok && t->enc == 2) ok = write_all(h, ws, (u32)wc * 2);
        else if (ok) {
            u8* bytes = (u8*)xalloc((size_t)wc * 2 + 1);
            for (int i = 0; i < wc; i++) {
                u16 c = (u16)ws[i];
                bytes[i * 2] = (u8)(c >> 8);
                bytes[i * 2 + 1] = (u8)(c & 0xFF);
            }
            ok = write_all(h, bytes, (u32)wc * 2);
            xfree(bytes);
        }
        xfree(ws);
    } else if (t->enc == 1) {
        int wc = MultiByteToWideChar(CP_UTF8, 0, (char*)utf8, (int)total, 0, 0);
        wchar_t* ws = (wchar_t*)xalloc((size_t)(wc > 0 ? wc : 1) * 2);
        if (wc > 0) MultiByteToWideChar(CP_UTF8, 0, (char*)utf8, (int)total, ws, wc);
        int n = WideCharToMultiByte(CP_ACP, 0, ws, wc, 0, 0, 0, 0);
        char* ab = (char*)xalloc((size_t)(n > 0 ? n : 1));
        if (n > 0) WideCharToMultiByte(CP_ACP, 0, ws, wc, ab, n, 0, 0);
        ok = write_all(h, ab, (u32)(n > 0 ? n : 0));
        xfree(ab); xfree(ws);
    } else {
        if (t->enc == 4) { u8 bom[3] = { 0xEF, 0xBB, 0xBF }; ok = write_all(h, bom, 3); }
        if (ok && total) ok = write_all(h, utf8, total);
    }
    xfree(utf8);
    CloseHandle(h);
    return ok;
}

static int tab_save(Tab* t, int saveAs) {
    if (!t->path[0] || saveAs) {
        ensure_comdlg();
        if (!pGetSave) return 0;
        wchar_t file[PATH_CAP];
        wcopy(file, t->path[0] ? t->path : t->title, PATH_CAP);
        OPENFILENAMEW ofn;
        memset(&ofn, 0, sizeof(ofn));
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = g_hwnd;
        ofn.lpstrFilter = L"Text documents (*.txt)\0*.txt\0All files (*.*)\0*.*\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = PATH_CAP;
        ofn.lpstrDefExt = L"txt";
        if (g_lastDir[0]) ofn.lpstrInitialDir = g_lastDir;
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
        if (!pGetSave(&ofn)) return 0;
        wcopy(t->path, file, PATH_CAP);
        update_last_dir(t->path);
        set_title_basename(t);
    }
    if (!write_file_all(t->path, t)) return 0;
    t->dirty = 0;
    t->missing = 0;
    schedule_session_save();
    return 1;
}

static void open_path_in_tab(const wchar_t* path) {
    if (g_tabCount >= MAX_TABS) return;
    /* reuse blank untouched active tab */
    Tab* cur = 0;
    if (g_tabCount > 0) cur = &g_tabs[g_active];
    int reuse = (g_tabCount == 0) || (cur && cur->path[0] == 0 && !cur->dirty && cur->pt.total == 0);
    if (!reuse && g_tabCount >= MAX_TABS) return;
    int idx;
    if (reuse) {
        idx = g_active;
        if (!cur) idx = g_active = 0;
        tab_clear_undo(cur);
        pt_free(&cur->pt);
        if (cur->origOwned) { xfree((void*)cur->origOwned); cur->origOwned = 0; }
        if (cur->mapBase) { UnmapViewOfFile(cur->mapBase); cur->mapBase = 0; }
        if (cur->mapHandle) { CloseHandle(cur->mapHandle); cur->mapHandle = 0; }
        if (cur->fileHandle && cur->fileHandle != INVALID_HANDLE_VALUE) { CloseHandle(cur->fileHandle); cur->fileHandle = 0; }
        memset(cur, 0, sizeof(*cur));
        if (g_tabCount == 0) g_tabCount = 1;
    } else {
        idx = g_tabCount++;
        memset(&g_tabs[idx], 0, sizeof(Tab));
    }
    Tab* t = &g_tabs[idx];
    wcopy(t->path, path, PATH_CAP);
    update_last_dir(t->path);
    set_title_basename(t);
    t->enc = 5; t->newline = 1;
    load_tab_file(t);
    t->topOffset = 0;
    t->topWrapRow = 0;
    t->hOffsetCol = 0;
    g_active = idx;
    ensure_tab_visible();
    update_window_title();
    schedule_session_save();
    redraw();
}

static int print_flush_chunk(HDC dc, const wchar_t* s, int n, int mx, int* y, int lineH, int pageH, int my) {
    if (*y + lineH > pageH - my) {
        if (!EndPage(dc)) return 0;
        if (StartPage(dc) <= 0) return 0;
        *y = my;
    }
    if (n > 0) TextOutW(dc, mx, *y, s, n);
    *y += lineH;
    return 1;
}

static void print_text_to_dc(Tab* t, HDC dc) {
    int dpiY = GetDeviceCaps(dc, LOGPIXELSY);
    int dpiX = GetDeviceCaps(dc, LOGPIXELSX);
    int pageW = GetDeviceCaps(dc, HORZRES);
    int pageH = GetDeviceCaps(dc, VERTRES);
    if (dpiY <= 0) dpiY = 96;
    if (dpiX <= 0) dpiX = 96;
    if (pageW <= 0 || pageH <= 0) return;
    int fontH = -MulDiv(11, dpiY, 72);
    if (fontH > -4) fontH = -4;
    HFONT font = CreateFontW(fontH, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                             FIXED_PITCH | FF_MODERN, L"Consolas");
    if (!font) return;
    HFONT oldF = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(0, 0, 0));
    TEXTMETRICW tm;
    GetTextMetricsW(dc, &tm);
    int lineH = tm.tmHeight + tm.tmExternalLeading;
    if (lineH < 1) lineH = 1;
    int cw = tm.tmAveCharWidth;
    if (cw < 1) cw = 1;
    int mx = MulDiv(3, dpiX, 4);
    int my = MulDiv(3, dpiY, 4);
    if (mx * 2 > pageW / 2) mx = pageW / 8;
    if (my * 2 > pageH / 4) my = pageH / 12;
    int cols = (pageW - 2 * mx) / cw;
    if (cols < 8) cols = 8;
    u32 total = t->pt.total;
    u8* utf8 = (u8*)xalloc(total ? total : 1);
    if (total) pt_copy(&t->pt, 0, total, utf8);
    int wc = total ? MultiByteToWideChar(CP_UTF8, 0, (char*)utf8, (int)total, 0, 0) : 0;
    wchar_t* ws = (wchar_t*)xalloc((size_t)(wc + 1) * sizeof(wchar_t));
    if (wc > 0) MultiByteToWideChar(CP_UTF8, 0, (char*)utf8, (int)total, ws, wc);
    ws[wc] = 0;
    xfree(utf8);
    wchar_t* out = (wchar_t*)xalloc((size_t)(cols + 2) * sizeof(wchar_t));
    DOCINFOW di;
    memset(&di, 0, sizeof(di));
    di.cbSize = sizeof(di);
    di.lpszDocName = L"Bloco de notas";
    int ok = 1;
    if (StartDocW(dc, &di) <= 0) ok = 0;
    if (ok) {
        if (StartPage(dc) <= 0) ok = 0;
        int y = my;
        int p = 0;
        if (wc == 0) ok = print_flush_chunk(dc, out, 0, mx, &y, lineH, pageH, my);
        while (ok && p < wc) {
            int outN = 0, tabCol = 0, had = 0;
            while (p < wc && ws[p] != L'\r' && ws[p] != L'\n') {
                wchar_t ch = ws[p++];
                had = 1;
                if (ch == L'\t') {
                    int spaces = 8 - (tabCol & 7);
                    while (spaces-- > 0) {
                        out[outN++] = L' ';
                        tabCol++;
                        if (outN >= cols) {
                            ok = print_flush_chunk(dc, out, outN, mx, &y, lineH, pageH, my);
                            outN = 0;
                            if (!ok) break;
                        }
                    }
                } else {
                    out[outN++] = ch;
                    tabCol++;
                    if (outN >= cols) {
                        ok = print_flush_chunk(dc, out, outN, mx, &y, lineH, pageH, my);
                        outN = 0;
                    }
                }
                if (!ok) break;
            }
            if (ok && (outN > 0 || !had)) ok = print_flush_chunk(dc, out, outN, mx, &y, lineH, pageH, my);
            if (ok && p < wc) {
                if (ws[p] == L'\r' && p + 1 < wc && ws[p + 1] == L'\n') p += 2;
                else p++;
            }
        }
        if (ok) {
            if (!EndPage(dc)) ok = 0;
            if (ok) EndDoc(dc);
            else AbortDoc(dc);
        } else {
            EndPage(dc);
            EndDoc(dc);
        }
    }
    xfree(out);
    xfree(ws);
    SelectObject(dc, oldF);
    DeleteObject(font);
}

static void print_tab(Tab* t) {
    if (!t || !t->loaded) return;
    ensure_comdlg();
    if (!pPrintDlg) return;
    PRINTDLGW pd;
    memset(&pd, 0, sizeof(pd));
    pd.lStructSize = sizeof(pd);
    pd.hwndOwner = g_hwnd;
    pd.Flags = PD_RETURNDC | PD_NOSELECTION | PD_NOPAGENUMS;
    if (pPrintDlg(&pd) && pd.hDC) {
        print_text_to_dc(t, pd.hDC);
        DeleteDC(pd.hDC);
    }
    if (pd.hDevMode) GlobalFree(pd.hDevMode);
    if (pd.hDevNames) GlobalFree(pd.hDevNames);
}

static void open_file_dialog(void) {
    ensure_comdlg();
    if (!pGetOpen) return;
    wchar_t* file = (wchar_t*)xalloc(32768 * sizeof(wchar_t));
    file[0] = 0;
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = L"Text documents (*.txt)\0*.txt\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = 32768;
    if (g_lastDir[0]) ofn.lpstrInitialDir = g_lastDir;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_EXPLORER;
    if (pGetOpen(&ofn)) {
        u32 fl = wlen(file);
        const wchar_t* p2 = file + fl + 1;
        if (*p2) {
            const wchar_t* dir = file;
            wchar_t full[PATH_CAP];
            while (*p2) {
                u32 flen = wlen(p2);
                u32 dl = wlen(dir);
                if (dl + 1 + flen + 1 < PATH_CAP) {
                    for (u32 i = 0; i < dl; i++) full[i] = dir[i];
                    u32 pos = dl;
                    if (pos > 0 && full[pos - 1] != L'\\' && full[pos - 1] != L'/') full[pos++] = L'\\';
                    for (u32 i = 0; i < flen; i++) full[pos + i] = p2[i];
                    full[pos + flen] = 0;
                    open_path_in_tab(full);
                }
                p2 += flen + 1;
            }
        } else open_path_in_tab(file);
    }
    xfree(file);
}

static void new_tab(void) {
    Tab* cur = 0;
    if (g_tabCount > 0) cur = &g_tabs[g_active];
    if (cur && cur->path[0] == 0 && !cur->dirty && cur->pt.total == 0) { redraw(); return; }
    if (g_tabCount >= MAX_TABS) return;
    int idx = g_tabCount++;
    tab_init_blank(&g_tabs[idx]);
    g_active = idx;
    ensure_tab_visible();
    update_window_title();
    schedule_session_save();
    redraw();
}

static void select_tab(int idx) {
    if (idx < 0 || idx >= g_tabCount) return;
    int wasLoaded = g_tabs[idx].loaded;
    g_active = idx;
    ensure_active_loaded();
    ensure_tab_visible();
    if (!wasLoaded) scroll_to_caret(&g_tabs[g_active]);
    update_window_title();
    schedule_session_save();
    redraw();
}

static void move_tab_index(int from, int to) {
    if (from < 0 || from >= g_tabCount || to < 0 || to >= g_tabCount || from == to) return;
    static Tab tmp;
    tmp = g_tabs[from];
    if (from < to) {
        for (int i = from; i < to; i++) g_tabs[i] = g_tabs[i + 1];
        g_tabs[to] = tmp;
    } else {
        for (int i = from; i > to; i--) g_tabs[i] = g_tabs[i - 1];
        g_tabs[to] = tmp;
    }
    g_active = to;
    ensure_tab_visible();
    update_window_title();
    schedule_session_save();
    redraw();
}

static void close_tab(int idx) {
    if (idx < 0 || idx >= g_tabCount) return;
    Tab* t = &g_tabs[idx];
    if (t->dirty) {
        int r = ask_save_changes_panel(t->title);
        if (r == IDCANCEL) return;
        if (r == IDYES) { if (!tab_save(t, 0)) return; }
    }
    tab_free(t);
    for (int i = idx; i + 1 < g_tabCount; i++) g_tabs[i] = g_tabs[i + 1];
    memset(&g_tabs[g_tabCount - 1], 0, sizeof(Tab));
    g_tabCount--;
    if (g_tabCount == 0) {
        g_tabCount = 1;
        tab_init_blank(&g_tabs[0]);
        g_active = 0;
    } else {
        if (g_active > idx) g_active--;
        if (g_active >= g_tabCount) g_active = g_tabCount - 1;
    }
    ensure_active_loaded();
    ensure_tab_visible();
    update_window_title();
    schedule_session_save();
    redraw();
}

/* ---------------- session loading (lazy) ---------------- */
static void get_session_path(wchar_t* out, u32 cap) {
    wchar_t base[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    if (!n || n >= MAX_PATH) { wcopy(out, L".", cap); return; }
    wchar_t dir[MAX_PATH + 32];
    wcopy(dir, base, MAX_PATH + 32);
    u32 l = wlen(dir);
    const wchar_t* sub = L"\\NativeNotepad";
    for (const wchar_t* p = sub; *p && l + 1 < MAX_PATH + 32; p++) dir[l++] = *p;
    dir[l] = 0;
    CreateDirectoryW(dir, 0);
    const wchar_t* fn = L"\\session.dat";
    for (const wchar_t* p = fn; *p && l + 1 < MAX_PATH + 32; p++) dir[l++] = *p;
    dir[l] = 0;
    if (l + 1 >= cap) l = cap - 1;
    memcpy(out, dir, (l + 1) * sizeof(wchar_t));
}

static u32 rd_u32(const u8* p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static void wr_u32(u8* p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }

static void tab_set_inline_text(Tab* t, const u8* data, u32 len, int dirty) {
    u8* buf = 0;
    if (len) { buf = (u8*)xalloc(len); memcpy(buf, data, len); }
    t->origOwned = buf;
    pt_init(&t->pt, buf, len);
    t->loaded = 1;
    t->dirty = dirty;
    t->enc = 5; t->newline = 1;
    /* detect newline in inline text */
    if (len) {
        u32 lim = len < 65536 ? len : 65536;
        for (u32 i = 0; i < lim; i++) {
            if (buf[i] == '\r') { t->newline = (i + 1 < len && buf[i + 1] == '\n') ? 1 : 2; break; }
            if (buf[i] == '\n') { t->newline = 3; break; }
        }
    }
}

static void load_session(void) {
    wchar_t spath[MAX_PATH + 64];
    get_session_path(spath, MAX_PATH + 64);
    HANDLE h = CreateFileW(spath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) { tab_init_blank(&g_tabs[0]); g_tabCount = 1; g_active = 0; return; }
    LARGE_INTEGER li;
    if (!GetFileSizeEx(h, &li) || li.QuadPart > 64ll * 1024 * 1024) { CloseHandle(h); tab_init_blank(&g_tabs[0]); g_tabCount = 1; g_active = 0; return; }
    u32 size = (u32)li.QuadPart;
    u8* data = (u8*)xalloc(size ? size : 1);
    DWORD got = 0;
    ReadFile(h, data, size, &got, 0);
    CloseHandle(h);
    u32 pos = 0;
    if (got < 20 || memcmp(data, "NPS1", 4) != 0) { xfree(data); tab_init_blank(&g_tabs[0]); g_tabCount = 1; g_active = 0; return; }
    pos = 4;
    u32 count = rd_u32(data + pos); pos += 4;
    i32 active = (i32)rd_u32(data + pos); pos += 4;
    i32 wl = (i32)rd_u32(data + pos); pos += 4;
    i32 wt = (i32)rd_u32(data + pos); pos += 4;
    i32 ww = (i32)rd_u32(data + pos); pos += 4;
    i32 wh = (i32)rd_u32(data + pos); pos += 4;
    if (ww > 200 && wh > 200 && ww < 10000 && wh < 10000) {
        g_haveSavedRect = 1; g_savedX = wl; g_savedY = wt; g_savedW = ww; g_savedH = wh;
    }
    if (count > MAX_TABS) count = MAX_TABS;
    for (u32 i = 0; i < count && pos + 24 <= got; i++) {
        u32 flags = rd_u32(data + pos); pos += 4;
        u32 pathBytes = rd_u32(data + pos); pos += 4;
        u32 caret = rd_u32(data + pos); pos += 4;
        u32 anchor = rd_u32(data + pos); pos += 4;
        u32 enc = rd_u32(data + pos); pos += 4;
        u32 nl = rd_u32(data + pos); pos += 4;
        if (pos + pathBytes + 4 > got) break;
        Tab* t = &g_tabs[g_tabCount];
        memset(t, 0, sizeof(Tab));
        u32 wc = MultiByteToWideChar(CP_UTF8, 0, (const char*)(data + pos), (int)pathBytes, t->path, PATH_CAP - 1);
        if (wc >= 0 && wc < PATH_CAP) t->path[wc] = 0; else t->path[0] = 0;
        pos += pathBytes;
        u32 textBytes = rd_u32(data + pos); pos += 4;
        if (pos + textBytes > got) break;
        t->enc = enc ? enc : 5;
        t->newline = nl ? nl : 1;
        set_title_basename(t);
        t->formatted = (flags & 4) ? 1 : 0;
        if (flags & 2 || !t->path[0]) {
            /* untitled: content stored inline */
            tab_set_inline_text(t, data + pos, textBytes, (flags & 1) ? 1 : 0);
            if (enc) t->enc = enc;
            if (nl) t->newline = nl;
        } else if (flags & 1) {
            /* dirty file tab: inline text stored, no disk read */
            tab_set_inline_text(t, data + pos, textBytes, 1);
            if (enc) t->enc = enc;
            if (nl) t->newline = nl;
        } else {
            /* clean file tab: lazy; do not touch disk until clicked/active */
            t->loaded = 0;
        }
        t->caret = caret; t->anchor = anchor;
        if (t->caret > t->pt.total && t->loaded) t->caret = t->pt.total;
        if (t->anchor > t->pt.total && t->loaded) t->anchor = t->pt.total;
        pos += textBytes;
        g_tabCount++;
    }
    if (pos + 8 <= got) {
        g_wordWrap = rd_u32(data + pos) != 0; pos += 4;
        u32 zm = rd_u32(data + pos); pos += 4;
        if (zm >= 50 && zm <= 300) g_zoom = (int)zm;
        if (pos + 4 <= got) {
            g_startMaximized = rd_u32(data + pos) != 0; pos += 4;
            if (pos + 4 <= got) {
                g_showStatus = rd_u32(data + pos) != 0; pos += 4;
                if (pos + 4 <= got) {
                    u32 db = rd_u32(data + pos); pos += 4;
                    if (db > 0 && pos + db <= got) {
                        int wc = MultiByteToWideChar(CP_UTF8, 0, (const char*)(data + pos), (int)db, g_lastDir, PATH_CAP - 1);
                        if (wc > 0) g_lastDir[wc] = 0; else g_lastDir[0] = 0;
                    }
                }
            }
        }
    }
    xfree(data);
    if (g_tabCount == 0) { tab_init_blank(&g_tabs[0]); g_tabCount = 1; }
    if (active < 0 || active >= g_tabCount) active = 0;
    g_active = active;
    /* active clean tab stays lazy until WM_APP_LOAD after ShowWindow */
}

static void save_session(void) {
    if (!g_needSessionSave) return;
    wchar_t spath[MAX_PATH + 64];
    get_session_path(spath, MAX_PATH + 64);
    /* compute size */
    size_t total = 28;
    for (int i = 0; i < g_tabCount; i++) {
        Tab* t = &g_tabs[i];
        u32 pathBytes = WideCharToMultiByte(CP_UTF8, 0, t->path, -1, 0, 0, 0, 0);
        if (pathBytes > 0) pathBytes--;
        u32 textBytes = 0;
        int storeText = (!t->loaded) ? 0 : ((t->path[0] == 0) || t->dirty);
        if (storeText && t->loaded) textBytes = t->pt.total;
        total += 24 + pathBytes + 4 + textBytes;
    }
    u32 dirBytes = 0;
    u32 dirChars = wlen(g_lastDir);
    if (dirChars) {
        int db = WideCharToMultiByte(CP_UTF8, 0, g_lastDir, (int)dirChars, 0, 0, 0, 0);
        if (db > 0) dirBytes = (u32)db;
    }
    u8* data = (u8*)xalloc(total + 20 + dirBytes);
    u32 pos = 0;
    memcpy(data + pos, "NPS1", 4); pos += 4;
    wr_u32(data + pos, (u32)g_tabCount); pos += 4;
    wr_u32(data + pos, (u32)g_active); pos += 4;
    RECT rc;
    WINDOWPLACEMENT wpl;
    memset(&wpl, 0, sizeof(wpl));
    wpl.length = sizeof(wpl);
    if (!GetWindowPlacement(g_hwnd, &wpl) || !GetWindowRect(g_hwnd, &rc)) GetWindowRect(g_hwnd, &rc);
    else rc = wpl.rcNormalPosition;
    wr_u32(data + pos, (u32)rc.left); pos += 4;
    wr_u32(data + pos, (u32)rc.top); pos += 4;
    wr_u32(data + pos, (u32)(rc.right - rc.left)); pos += 4;
    wr_u32(data + pos, (u32)(rc.bottom - rc.top)); pos += 4;
    /* header consumed by loader: magic,count,active,left,top,w,h = 28 bytes */
    for (int i = 0; i < g_tabCount; i++) {
        Tab* t = &g_tabs[i];
        u32 flags = (t->dirty ? 1u : 0u) | ((!t->path[0]) ? 2u : 0u) | (t->formatted ? 4u : 0u);
        int storeText = t->loaded && ((t->path[0] == 0) || t->dirty);
        u32 textBytes = storeText ? t->pt.total : 0;
        wr_u32(data + pos, flags); pos += 4;
        u32 pb = WideCharToMultiByte(CP_UTF8, 0, t->path, -1, 0, 0, 0, 0);
        if (pb > 0) pb--;
        wr_u32(data + pos, pb); pos += 4;
        wr_u32(data + pos, t->caret); pos += 4;
        wr_u32(data + pos, t->anchor); pos += 4;
        wr_u32(data + pos, t->enc ? t->enc : 5); pos += 4;
        wr_u32(data + pos, t->newline ? t->newline : 1); pos += 4;
        if (pb) WideCharToMultiByte(CP_UTF8, 0, t->path, -1, (char*)(data + pos), (int)pb, 0, 0);
        pos += pb;
        wr_u32(data + pos, textBytes); pos += 4;
        if (textBytes) pt_copy(&t->pt, 0, textBytes, data + pos);
        pos += textBytes;
    }
    wr_u32(data + pos, (u32)g_wordWrap); pos += 4;
    wr_u32(data + pos, (u32)g_zoom); pos += 4;
    wr_u32(data + pos, IsZoomed(g_hwnd) ? 1u : 0u); pos += 4;
    wr_u32(data + pos, g_showStatus ? 1u : 0u); pos += 4;
    wr_u32(data + pos, dirBytes); pos += 4;
    if (dirBytes) {
        WideCharToMultiByte(CP_UTF8, 0, g_lastDir, (int)dirChars, (char*)(data + pos), (int)dirBytes, 0, 0);
        pos += dirBytes;
    }
    wchar_t tpath[MAX_PATH + 80];
    wcopy(tpath, spath, MAX_PATH + 80);
    u32 tl = wlen(tpath);
    const wchar_t* tmpExt = L".tmp";
    for (const wchar_t* q = tmpExt; *q && tl + 1 < MAX_PATH + 80; q++) tpath[tl++] = *q;
    tpath[tl] = 0;
    HANDLE h = CreateFileW(tpath, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD w = 0;
        WriteFile(h, data, pos, &w, 0);
        CloseHandle(h);
        if (!MoveFileExW(tpath, spath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            CopyFileW(tpath, spath, FALSE);
            DeleteFileW(tpath);
        }
    } else {
        h = CreateFileW(spath, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD w = 0;
            WriteFile(h, data, pos, &w, 0);
            CloseHandle(h);
        }
    }
    xfree(data);
}

static void schedule_session_save(void) {
    if (g_hwnd && g_needSessionSave) SetTimer(g_hwnd, 3, 600, 0);
}

/* ---------------- menus ---------------- */
enum { M_NONE = 0, M_FILE, M_EDIT, M_VIEW, M_H1, M_LIST, M_MORE, M_CTX, M_TABCTX };
enum {
    A_NONE = 0, A_NEW, A_OPEN, A_RELOAD, A_SAVE, A_SAVEAS, A_PRINT, A_CLOSE, A_CLOSE_OTHERS, A_CLOSE_ALL, A_EXIT,
    A_UNDO, A_REDO, A_CUT, A_COPY, A_PASTE, A_SELALL,
    A_FIND, A_REPLACE, A_TIME,
    A_WORDWRAP, A_STATUSBAR,
    A_ZOOM_IN, A_ZOOM_OUT, A_ZOOM_RESET,
    A_H1, A_H2, A_H3, A_H0, A_BULLET, A_NUM
};
typedef struct MenuItemDef {
    const wchar_t* label;
    const wchar_t* key;
    int act;
} MenuItemDef;

static const MenuItemDef menuFileItems[] = {
    { L"Novo separador", L"Ctrl+N", A_NEW },
    { L"Abrir...", L"Ctrl+O", A_OPEN },
    { L"Recarregar", L"Ctrl+R", A_RELOAD },
    { L"Guardar", L"Ctrl+S", A_SAVE },
    { L"Guardar como...", L"Ctrl+Shift+S", A_SAVEAS },
    { L"Imprimir...", L"Ctrl+P", A_PRINT },
    { L"Fechar separador", L"Ctrl+W", A_CLOSE },
    { L"Sair", L"Alt+F4", A_EXIT },
};
static const MenuItemDef menuEditItems[] = {
    { L"Anular", L"Ctrl+Z", A_UNDO },
    { L"Repetir", L"Ctrl+Y", A_REDO },
    { L"Cortar", L"Ctrl+X", A_CUT },
    { L"Copiar", L"Ctrl+C", A_COPY },
    { L"Colar", L"Ctrl+V", A_PASTE },
    { L"Selecionar tudo", L"Ctrl+A", A_SELALL },
    { L"Localizar...", L"Ctrl+F", A_FIND },
    { L"Substituir...", L"Ctrl+H", A_REPLACE },
    { L"Hora/data", L"F5", A_TIME },
};
static const MenuItemDef menuViewItems[] = {
    { L"Quebra de linha", 0, A_WORDWRAP },
    { L"Barra de estado", 0, A_STATUSBAR },
    { L"Aumentar zoom", L"Ctrl++", A_ZOOM_IN },
    { L"Reduzir zoom", L"Ctrl+-", A_ZOOM_OUT },
    { L"Restaurar zoom", L"Ctrl+0", A_ZOOM_RESET },
};
static const MenuItemDef menuH1Items[] = {
    { L"Título 1", 0, A_H1 },
    { L"Título 2", 0, A_H2 },
    { L"Título 3", 0, A_H3 },
    { L"Texto normal", 0, A_H0 },
};
static const MenuItemDef menuListItems[] = {
    { L"Lista com marcas", 0, A_BULLET },
    { L"Lista numerada", 0, A_NUM },
};
static const MenuItemDef menuMoreItems[] = {
    { L"Selecionar tudo", L"Ctrl+A", A_SELALL },
    { L"Aumentar zoom", L"Ctrl++", A_ZOOM_IN },
    { L"Reduzir zoom", L"Ctrl+-", A_ZOOM_OUT },
    { L"Restaurar zoom", L"Ctrl+0", A_ZOOM_RESET },
};
static const MenuItemDef menuCtxItems[] = {
    { L"Anular", L"Ctrl+Z", A_UNDO },
    { L"Repetir", L"Ctrl+Y", A_REDO },
    { L"Cortar", L"Ctrl+X", A_CUT },
    { L"Copiar", L"Ctrl+C", A_COPY },
    { L"Colar", L"Ctrl+V", A_PASTE },
    { L"Selecionar tudo", L"Ctrl+A", A_SELALL },
};
static const MenuItemDef menuTabCtxItems[] = {
    { L"Fechar", 0, A_CLOSE },
    { L"Fechar outros", 0, A_CLOSE_OTHERS },
    { L"Fechar todos", 0, A_CLOSE_ALL },
};

static const MenuItemDef* menu_items(int id, int* count) {
    switch (id) {
    case M_FILE: *count = (int)(sizeof(menuFileItems) / sizeof(menuFileItems[0])); return menuFileItems;
    case M_EDIT: *count = (int)(sizeof(menuEditItems) / sizeof(menuEditItems[0])); return menuEditItems;
    case M_VIEW: *count = (int)(sizeof(menuViewItems) / sizeof(menuViewItems[0])); return menuViewItems;
    case M_H1: *count = (int)(sizeof(menuH1Items) / sizeof(menuH1Items[0])); return menuH1Items;
    case M_LIST: *count = (int)(sizeof(menuListItems) / sizeof(menuListItems[0])); return menuListItems;
    case M_MORE: *count = (int)(sizeof(menuMoreItems) / sizeof(menuMoreItems[0])); return menuMoreItems;
    case M_CTX: *count = (int)(sizeof(menuCtxItems) / sizeof(menuCtxItems[0])); return menuCtxItems;
    case M_TABCTX: *count = (int)(sizeof(menuTabCtxItems) / sizeof(menuTabCtxItems[0])); return menuTabCtxItems;
    }
    *count = 0;
    return 0;
}
static int menu_anchor_x_dip10(int id) {
    switch (id) {
    case M_FILE: return 40;
    case M_EDIT: return 808;
    case M_VIEW: return 1448;
    case M_H1: return 2184;
    case M_LIST: return 2752;
    case M_MORE: return 3960;
    }
    return 0;
}
static int g_ctxX = 0, g_ctxY = 0;
static void menu_popup_rect(int id, int* x, int* y, int* w, int* h) {
    int count = 0;
    menu_items(id, &count);
    *w = S(220);
    *h = count * S(30) + S(8);
    int px, py;
    if (id == M_CTX || id == M_TABCTX) {
        px = g_ctxX; py = g_ctxY;
    } else {
        px = g_ox + S10(menu_anchor_x_dip10(id));
        py = g_menuY + g_menuH + S(2);
    }
    if (px + *w > g_ox + g_contentW - 2) px = g_ox + g_contentW - 2 - *w;
    if (px < g_ox) px = g_ox;
    if (id == M_CTX || id == M_TABCTX) {
        if (py + *h > g_editorBottom) py = g_editorBottom - *h;
        if (py < 0) py = 0;
    }
    *x = px;
    *y = py;
}

/* ---------------- layout / painting ---------------- */
static int S(int dip) { return MulDiv(dip, g_dpi, 96); }
static int S10(int tenths) { return MulDiv(tenths, g_dpi, 960); }
static int R(int px125) { return MulDiv(px125, g_dpi, 120); }

static void compute_layout(void) {
    RECT rc; GetClientRect(g_hwnd, &rc);
    g_width = rc.right - rc.left;
    g_height = rc.bottom - rc.top;
    g_margin = IsZoomed(g_hwnd) ? 0 : S10(64); /* 6.4 DIP invisible frame margin */
    if (!IsZoomed(g_hwnd) && g_margin < 2) g_margin = 2;
    g_ox = g_margin;
    g_contentW = g_width - 2 * g_margin;
    g_contentH = g_height - g_margin;
    if (g_contentW < 100) g_contentW = 100;
    if (g_contentH < 100) g_contentH = 100;
    g_tabW = S(80);
    g_titleH = S10(416); /* 41.6 DIP */
    g_tabH = g_titleH;
    g_menuY = g_titleH;
    g_menuH = S(32);
    g_findH = g_findMode ? S(40) : 0;
    g_editorTop = g_menuY + g_menuH + g_findH;
    g_statusH = g_showStatus ? S(32) : 0;
    g_editorBottom = g_contentH - g_statusH;
    if (g_editorBottom < g_editorTop) g_editorBottom = g_editorTop;
    g_statusTop = g_editorBottom;
    g_editorLeft = g_ox;
    g_editorRight = g_ox + g_contentW;
}

static int tab_viewport_l(void) { return g_ox + S10(416); }
static int tab_viewport_r(void) { return g_ox + S10(4112); }
static int tab_cover_w(void) { return S10(432); }
static int tab_overflow(void) {
    int vw = tab_viewport_r() - tab_viewport_l();
    return g_tabCount * g_tabW + S10(48) > vw;
}
static int tab_max_off(void) {
    int vw = S10(3696);
    int max = g_tabCount * g_tabW + S10(48) - vw;
    return max > 0 ? max : 0;
}
static int tab_cell_x(int index) {
    return g_ox + S10(464) + index * g_tabW - g_tabOffPx;
}
static int visible_tabs_count(void) {
    if (g_tabW <= 0) return 1;
    int n = g_contentW / g_tabW;
    return n < 1 ? 1 : n;
}
static void ensure_tab_visible(void) {
    int max = tab_max_off();
    if (!tab_overflow()) { g_tabOffPx = 0; return; }
    int tabW = g_tabW;
    int cell = g_ox + S10(464) + g_active * tabW - g_tabOffPx;
    int vpL = tab_viewport_l() + tab_cover_w();
    int vpR = tab_viewport_r() - tab_cover_w();
    if (cell < vpL || cell + tabW > vpR) {
        int want = (g_active - 2) * tabW;
        if (want < 0) want = 0;
        if (want > max) want = max;
        g_tabOffPx = want;
    }
    if (g_tabOffPx < 0) g_tabOffPx = 0;
    if (g_tabOffPx > max) g_tabOffPx = max;
}

static u32 count_utf8_chars(Tab* t, u32 start, u32 len) {
    static u8 buf[4096];
    if (start > t->pt.total) start = t->pt.total;
    if (len > t->pt.total - start) len = t->pt.total - start;
    u32 count = 0, pos = start, end = start + len;
    while (pos < end) {
        u32 chunk = end - pos;
        if (chunk > sizeof(buf)) chunk = sizeof(buf);
        pt_copy(&t->pt, pos, chunk, buf);
        for (u32 i = 0; i < chunk; i++) {
            if ((buf[i] & 0xC0) != 0x80) count++;
        }
        pos += chunk;
    }
    return count;
}
static void status_strings(Tab* t, int* outLine, int* outCol, u32* outChars) {
    u32 caret = t->caret;
    if (caret > t->pt.total) caret = t->pt.total;
    int line = 1 + (int)pt_nl_prefix(&t->pt, caret);
    u32 nl = pt_rfind_nl(&t->pt, caret);
    u32 lineStart = (nl == 0xFFFFFFFFu) ? 0 : nl + 1;
    int col = 1 + (int)count_utf8_chars(t, lineStart, caret > lineStart ? caret - lineStart : 0);
    if (!t->charCacheValid) {
        t->charCache = count_utf8_chars(t, 0, t->pt.total);
        t->charCacheValid = 1;
    }
    *outLine = line; *outCol = col; *outChars = t->charCache;
}

static int count_visible_lines(void) {
    int h = g_editorBottom - g_editorTop - S(16) * 2;
    if (h < g_lineH) return 1;
    return h / g_lineH;
}

static int editor_visible_cols(void) {
    int padL = g_ox + S10(168);
    int cols = (g_editorRight - padL - S(14)) / g_cw;
    if (cols < 1) cols = 1;
    return cols;
}
static int wrap_max_cols(void) { return editor_visible_cols(); }
static u32 line_disp_len(const u8* raw, u32 rawLen) {
    u32 col = 0;
    for (u32 i = 0; i < rawLen; i++) {
        if (raw[i] == '\t') col += 8 - (col & 7);
        else col++;
    }
    return col;
}
static u32 raw_to_vis_col(const u8* raw, u32 rawLen, u32 rawOff) {
    if (rawOff > rawLen) rawOff = rawLen;
    u32 col = 0;
    for (u32 i = 0; i < rawOff; i++) {
        if (raw[i] == '\t') col += 8 - (col & 7);
        else col++;
    }
    return col;
}
static u32 vis_col_to_raw(const u8* raw, u32 rawLen, u32 visCol) {
    u32 col = 0;
    for (u32 i = 0; i < rawLen; i++) {
        if (raw[i] == '\t') {
            u32 nxt = col + (8 - (col & 7));
            if (visCol < nxt) return i;
            col = nxt;
        } else {
            if (visCol <= col) return i;
            col++;
            if (col > visCol) return i;
        }
    }
    return rawLen;
}
static u32 expand_line_disp(const u8* raw, u32 rawLen, u8* disp, u32 cap) {
    u32 dl = 0, col = 0;
    for (u32 i = 0; i < rawLen && dl + 8 < cap; i++) {
        if (raw[i] == '\t') {
            u32 to = 8 - (col & 7);
            while (to-- && dl < cap) { disp[dl++] = ' '; col++; }
        } else { disp[dl++] = raw[i]; col++; }
    }
    return dl;
}
static int wrap_chunks_disp(const u8* disp, u32 dl, u32* starts, u32* lens, int maxChunks) {
    int mc = wrap_max_cols();
    if (dl == 0) { if (maxChunks > 0) { starts[0] = 0; lens[0] = 0; } return 1; }
    int n = 0;
    u32 pos = 0;
    while (pos < dl && n < maxChunks) {
        u32 len = dl - pos;
        if (len > (u32)mc) {
            len = (u32)mc;
            if (pos + len < dl) {
                u32 br = 0;
                for (u32 i = len; i > 0; i--) {
                    if (disp[pos + i - 1] == ' ') { br = i; break; }
                }
                if (br > 0) len = br;
            }
        }
        starts[n] = pos; lens[n] = len; n++;
        pos += len;
    }
    if (n == 0) { starts[0] = 0; lens[0] = 0; return 1; }
    return n;
}
static u32 wrap_rows_for_raw(const u8* raw, u32 rawLen) {
    static u8 disp[LINE_BUF];
    static u32 st[WRAP_CHUNKS], ln[WRAP_CHUNKS];
    u32 dl = expand_line_disp(raw, rawLen, disp, sizeof(disp));
    return (u32)wrap_chunks_disp(disp, dl, st, ln, WRAP_CHUNKS);
}
static u32 line_wrap_rows_at(Tab* t, u32 lineStart, u32* nextOut) {
    static u8 line[LINE_BUF];
    u32 outLen = 0, lineBytes = 0, next = t->pt.total;
    pt_next_line(&t->pt, lineStart, line, LINE_BUF - 8, &outLen, &lineBytes, &next);
    if (nextOut) *nextOut = next;
    u32 rl = outLen;
    if (rl > 0 && line[rl - 1] == '\r') rl--;
    return wrap_rows_for_raw(line, rl);
}
static void line_wrap_load(Tab* t, u32 lineStart, u8* line, u8* disp, u32* starts, u32* lens,
                           int* rows, u32* rawLen, u32* nextOut, u32* dlOut) {
    u32 outLen = 0, lineBytes = 0, next = t->pt.total;
    pt_next_line(&t->pt, lineStart, line, LINE_BUF - 8, &outLen, &lineBytes, &next);
    u32 rl = outLen;
    if (rl > 0 && line[rl - 1] == '\r') rl--;
    u32 dl = expand_line_disp(line, rl, disp, LINE_BUF);
    *rawLen = rl;
    *nextOut = next;
    *dlOut = dl;
    *rows = wrap_chunks_disp(disp, dl, starts, lens, WRAP_CHUNKS);
}
static int wrap_chunk_for_col(u32 visCol, const u32* starts, const u32* lens, int rows) {
    for (int r = 0; r < rows; r++) {
        u32 s = starts[r], e = s + lens[r];
        if (visCol >= s && visCol < e) return r;
    }
    return rows > 0 ? rows - 1 : 0;
}

static void scroll_to_caret(Tab* t) {
    if (!t->loaded) return;
    u32 caret = t->caret;
    if (caret > t->pt.total) caret = t->pt.total;
    u32 lineStart = pt_line_start(&t->pt, caret);
    if (!g_wordWrap) {
        t->topWrapRow = 0;
        if (lineStart < t->topOffset) t->topOffset = lineStart;
        else {
            u32 row = pt_nl_range(&t->pt, t->topOffset, caret);
            int vis = count_visible_lines();
            while (row >= (u32)vis) {
                u8 tmp[1]; u32 next = t->topOffset;
                pt_next_line(&t->pt, t->topOffset, tmp, 0, 0, 0, &next);
                if (next <= t->topOffset || next > t->pt.total) break;
                t->topOffset = next;
                row--;
            }
        }
        static u8 sl[LINE_BUF];
        u32 outLen = 0, lb = 0, nx = t->pt.total;
        pt_next_line(&t->pt, lineStart, sl, LINE_BUF - 8, &outLen, &lb, &nx);
        u32 rl = outLen;
        if (rl > 0 && sl[rl - 1] == '\r') rl--;
        u32 ro = caret > lineStart ? caret - lineStart : 0;
        if (ro > rl) ro = rl;
        u32 vc = raw_to_vis_col(sl, rl, ro);
        int cols = editor_visible_cols();
        if (vc < t->hOffsetCol) t->hOffsetCol = vc;
        else if (vc >= t->hOffsetCol + (u32)cols) t->hOffsetCol = vc - (u32)cols + 1;
        return;
    }
    if (t->topOffset > t->pt.total) { t->topOffset = 0; t->topWrapRow = 0; }
    if (lineStart < t->topOffset) { t->topOffset = lineStart; t->topWrapRow = 0; }
    static u8 line[LINE_BUF], disp[LINE_BUF];
    static u32 starts[WRAP_CHUNKS], lens[WRAP_CHUNKS];
    int rows = 0; u32 rawLen = 0, next = t->pt.total, dl = 0;
    line_wrap_load(t, lineStart, line, disp, starts, lens, &rows, &rawLen, &next, &dl);
    u32 rawOff = caret > lineStart ? caret - lineStart : 0;
    if (rawOff > rawLen) rawOff = rawLen;
    u32 visCol = raw_to_vis_col(line, rawLen, rawOff);
    int caretChunk = wrap_chunk_for_col(visCol, starts, lens, rows);
    int vis = count_visible_lines();
    if (vis < 1) vis = 1;
    u32 row = 0;
    if (t->topOffset == lineStart) {
        u32 topRows = line_wrap_rows_at(t, lineStart, 0);
        if (topRows == 0) topRows = 1;
        if (t->topWrapRow >= topRows) t->topWrapRow = topRows - 1;
        if ((u32)caretChunk < t->topWrapRow) t->topWrapRow = (u32)caretChunk;
        row = (u32)caretChunk - t->topWrapRow;
    } else {
        u32 nx = 0;
        u32 topRows = line_wrap_rows_at(t, t->topOffset, &nx);
        if (topRows == 0) topRows = 1;
        if (t->topWrapRow >= topRows) t->topWrapRow = topRows - 1;
        row = topRows - t->topWrapRow;
        u32 cur = nx;
        int guard = 0;
        while (cur < lineStart && guard++ < 100000) {
            u32 n2 = 0;
            u32 r = line_wrap_rows_at(t, cur, &n2);
            row += r;
            if (n2 <= cur || n2 > t->pt.total) break;
            cur = n2;
        }
        if (cur != lineStart) {
            t->topOffset = lineStart;
            t->topWrapRow = 0;
            row = (u32)caretChunk;
        } else {
            row += (u32)caretChunk;
        }
    }
    if (row >= (u32)vis) {
        while (row >= (u32)vis && t->topOffset != lineStart) {
            u32 nx = 0;
            u32 r = line_wrap_rows_at(t, t->topOffset, &nx);
            if (r == 0) r = 1;
            if (t->topWrapRow >= r) t->topWrapRow = r - 1;
            u32 rem = r - t->topWrapRow;
            if (nx <= t->topOffset || nx > t->pt.total) break;
            t->topOffset = nx;
            t->topWrapRow = 0;
            row = row > rem ? row - rem : 0;
            if (nx > lineStart) break;
        }
        if (row >= (u32)vis && t->topOffset == lineStart) {
            t->topWrapRow += row - (u32)vis + 1;
            u32 topRows = line_wrap_rows_at(t, t->topOffset, 0);
            if (topRows == 0) topRows = 1;
            if (t->topWrapRow >= topRows) t->topWrapRow = topRows - 1;
        }
    }
}

static void scrollbar_refresh(Tab* t) {
    g_sbActive = 0;
    g_sbTotalRows = 0;
    g_sbTopRow = 0;
    g_sbVis = count_visible_lines();
    g_hsActive = 0;
    g_hsTotalCols = 0;
    g_hsLeftCol = 0;
    g_hsVisCols = editor_visible_cols();
    if (!t || !t->loaded) return;
    u32 totalRows = 0, top = 0;
    if (!g_wordWrap) {
        totalRows = 1 + pt_nl_prefix(&t->pt, t->pt.total);
        u32 tl = pt_nl_prefix(&t->pt, t->topOffset);
        if (tl >= totalRows) tl = totalRows - 1;
        top = tl;
    } else {
        int wcols = wrap_max_cols();
        if (t->wrapRowsValid && t->wrapRowsColsCache == (u32)wcols) {
            totalRows = t->wrapRowsCache;
            if (t->wrapTopValid && t->wrapTopColsCache == (u32)wcols &&
                t->wrapTopOffsetCache == t->topOffset && t->wrapTopWrapRowCache == t->topWrapRow) {
                top = t->wrapTopCache;
            } else {
                u32 lineStart = 0, acc = 0;
                int guard = 0;
                top = 0;
                while (guard++ < 2000000) {
                    u32 next = 0;
                    u32 rows = line_wrap_rows_at(t, lineStart, &next);
                    if (rows == 0) rows = 1;
                    if (lineStart == t->topOffset) {
                        u32 wr = t->topWrapRow < rows ? t->topWrapRow : rows - 1;
                        top = acc + wr;
                        break;
                    }
                    acc += rows;
                    if (next <= lineStart || next >= t->pt.total) break;
                    lineStart = next;
                }
                if (t->topOffset >= t->pt.total && totalRows > 0) top = totalRows - 1;
                t->wrapTopCache = top;
                t->wrapTopColsCache = (u32)wcols;
                t->wrapTopOffsetCache = t->topOffset;
                t->wrapTopWrapRowCache = t->topWrapRow;
                t->wrapTopValid = 1;
            }
        } else {
            u32 lineStart = 0;
            int guard = 0;
            while (guard++ < 2000000) {
                u32 next = 0;
                u32 rows = line_wrap_rows_at(t, lineStart, &next);
                if (rows == 0) rows = 1;
                if (lineStart == t->topOffset) {
                    u32 wr = t->topWrapRow < rows ? t->topWrapRow : rows - 1;
                    top = totalRows + wr;
                }
                totalRows += rows;
                if (next <= lineStart || next >= t->pt.total) break;
                lineStart = next;
            }
            if (t->topOffset >= t->pt.total && totalRows > 0) top = totalRows - 1;
            t->wrapRowsCache = totalRows;
            t->wrapRowsColsCache = (u32)wcols;
            t->wrapRowsValid = 1;
            t->wrapTopCache = top;
            t->wrapTopColsCache = (u32)wcols;
            t->wrapTopOffsetCache = t->topOffset;
            t->wrapTopWrapRowCache = t->topWrapRow;
            t->wrapTopValid = 1;
        }
    }
    g_sbTotalRows = totalRows;
    g_sbTopRow = top;
    int startY = g_editorTop + S(16) - 1;
    int trackY = startY;
    int trackH = g_sbVis * g_lineH;
    int sbX = g_editorRight - S(10);
    int sbW = S(6);
    if (totalRows > (u32)g_sbVis && trackH >= 1) {
        int minThumb = S(24);
        if (minThumb > trackH) minThumb = trackH;
        int thumbH = (int)((u64)trackH * (u32)g_sbVis / totalRows);
        if (thumbH < minThumb) thumbH = minThumb;
        if (thumbH > trackH) thumbH = trackH;
        u32 maxTop = totalRows - (u32)g_sbVis;
        int maxThumbY = trackH - thumbH;
        int thumbY = trackY;
        if (maxTop > 0 && maxThumbY > 0) {
            u32 tt = top > maxTop ? maxTop : top;
            thumbY += (int)((u64)maxThumbY * tt / maxTop);
        }
        g_sbTrackX = sbX;
        g_sbTrackY = trackY;
        g_sbTrackW = sbW;
        g_sbThumbY = thumbY;
        g_sbThumbH = thumbH;
        g_sbActive = 1;
    }
    if (!g_wordWrap) {
        u32 maxCols = 0;
        if (t->maxColsValid) {
            maxCols = t->maxColsCache;
        } else {
            u32 ls = 0;
            static u8 hl[LINE_BUF];
            int guard = 0;
            while (guard++ < 2000000) {
                u32 ol = 0, lb = 0, nx = t->pt.total;
                pt_next_line(&t->pt, ls, hl, LINE_BUF - 8, &ol, &lb, &nx);
                u32 rl = ol;
                if (rl > 0 && hl[rl - 1] == '\r') rl--;
                u32 dl = line_disp_len(hl, rl);
                if (dl > maxCols) maxCols = dl;
                if (nx <= ls || nx >= t->pt.total) break;
                ls = nx;
            }
            t->maxColsCache = maxCols;
            t->maxColsValid = 1;
        }
        int visC = g_hsVisCols;
        u32 maxOff = maxCols > (u32)visC ? maxCols - (u32)visC : 0;
        if (t->hOffsetCol > maxOff) t->hOffsetCol = maxOff;
        g_hsTotalCols = maxCols;
        g_hsLeftCol = t->hOffsetCol;
        if (maxCols > (u32)visC) {
            int padL = g_ox + S10(168);
            int hsX = padL;
            int hsW = g_editorRight - S(10) - padL - S(4);
            int hsY = g_editorBottom - S(8);
            int hsH = S(6);
            if (hsW > S(20) && hsY > g_editorTop) {
                int minThumb = S(24);
                if (minThumb > hsW) minThumb = hsW;
                int thumbW = (int)((u64)hsW * (u32)visC / maxCols);
                if (thumbW < minThumb) thumbW = minThumb;
                if (thumbW > hsW) thumbW = hsW;
                int maxThumbX = hsW - thumbW;
                int thumbX = hsX;
                if (maxOff > 0 && maxThumbX > 0) {
                    u32 ll = t->hOffsetCol > maxOff ? maxOff : t->hOffsetCol;
                    thumbX += (int)((u64)maxThumbX * ll / maxOff);
                }
                g_hsTrackX = hsX;
                g_hsTrackY = hsY;
                g_hsTrackW = hsW;
                g_hsTrackH = hsH;
                g_hsThumbX = thumbX;
                g_hsThumbW = thumbW;
                g_hsActive = 1;
            }
        }
    } else {
        t->hOffsetCol = 0;
    }
}

static void set_left_col(Tab* t, u32 target) {
    int vis = g_hsVisCols > 0 ? g_hsVisCols : editor_visible_cols();
    u32 maxOff = g_hsTotalCols > (u32)vis ? g_hsTotalCols - (u32)vis : 0;
    if (target > maxOff) target = maxOff;
    t->hOffsetCol = target;
}

static void set_top_visual_row(Tab* t, u32 target) {
    int vis = g_sbVis > 0 ? g_sbVis : count_visible_lines();
    u32 total = g_sbTotalRows;
    u32 maxTop = total > (u32)vis ? total - (u32)vis : 0;
    if (target > maxTop) target = maxTop;
    if (!g_wordWrap) {
        u32 ls = 0;
        for (u32 i = 0; i < target; i++) {
            u8 tmp[1];
            u32 next = ls;
            pt_next_line(&t->pt, ls, tmp, 0, 0, 0, &next);
            if (next <= ls || next > t->pt.total) break;
            ls = next;
        }
        t->topOffset = ls;
        t->topWrapRow = 0;
        return;
    }
    u32 lineStart = 0, acc = 0;
    int guard = 0;
    while (guard++ < 2000000) {
        u32 next = 0;
        u32 rows = line_wrap_rows_at(t, lineStart, &next);
        if (rows == 0) rows = 1;
        if (target < acc + rows) {
            t->topOffset = lineStart;
            t->topWrapRow = target - acc;
            return;
        }
        acc += rows;
        if (next <= lineStart || next >= t->pt.total) {
            t->topOffset = lineStart;
            t->topWrapRow = rows - 1;
            return;
        }
        lineStart = next;
    }
    t->topOffset = 0;
    t->topWrapRow = 0;
}

static void wappend(wchar_t* b, int* n, const wchar_t* s) {
    while (*s) b[(*n)++] = *s++;
}
static void wappend_int(wchar_t* b, int* n, int v) {
    wchar_t tmp[24]; int tl = 0;
    if (v < 0) { b[(*n)++] = L'-'; v = -v; }
    if (v == 0) tmp[tl++] = L'0';
    while (v > 0 && tl < 20) { tmp[tl++] = (wchar_t)(L'0' + v % 10); v /= 10; }
    while (tl > 0) b[(*n)++] = tmp[--tl];
}

static void aa_pixel(int x, int y, u32 col, u32 cov) {
    if (x < 0 || y < 0 || x >= gfx.bw || y >= gfx.bh) return;
    u32* p = &gfx.bits[y * gfx.bw + x];
    *p = blend_pixel(col, *p, cov);
}
static void aa_circle(int cx, int cy, int r, u32 col) {
    if (r <= 0) return;
    int cx8 = cx * 8, cy8 = cy * 8, r8 = r * 8;
    int r2 = r8 * r8;
    for (int y = cy - r - 1; y <= cy + r + 1; y++) {
        for (int x = cx - r - 1; x <= cx + r + 1; x++) {
            int cnt = 0;
            for (int sy = 0; sy < 4; sy++) {
                int dy = (y * 8 + sy * 2 + 1) - cy8;
                for (int sx = 0; sx < 4; sx++) {
                    int dx = (x * 8 + sx * 2 + 1) - cx8;
                    if (dx * dx + dy * dy <= r2) cnt++;
                }
            }
            if (cnt) aa_pixel(x, y, col, (u32)(cnt * 255 / 16));
        }
    }
}
static void aa_line(int x0, int y0, int x1, int y1, int thick, u32 col) {
    if (thick < 1) thick = 1;
    long long x0s = (long long)x0 * 8, y0s = (long long)y0 * 8;
    long long vx = (long long)(x1 - x0) * 8, vy = (long long)(y1 - y0) * 8;
    long long len2 = vx * vx + vy * vy;
    int h = thick / 2 + 2;
    int minx = (x0 < x1 ? x0 : x1) - h, maxx = (x0 > x1 ? x0 : x1) + h;
    int miny = (y0 < y1 ? y0 : y1) - h, maxy = (y0 > y1 ? y0 : y1) + h;
    long long rad = (long long)thick * 4; /* half thickness in 1/8 px units */
    long long rad2 = rad * rad;
    for (int y = miny; y <= maxy; y++) {
        for (int x = minx; x <= maxx; x++) {
            int cnt = 0;
            for (int sy = 0; sy < 4; sy++) {
                for (int sx = 0; sx < 4; sx++) {
                    long long px = (long long)x * 8 + sx * 2 + 1;
                    long long py = (long long)y * 8 + sy * 2 + 1;
                    long long wx = px - x0s, wy = py - y0s;
                    long long qx, qy;
                    if (len2 > 0) {
                        long long t = wx * vx + wy * vy;
                        if (t < 0) t = 0;
                        else if (t > len2) t = len2;
                        qx = wx * len2 - vx * t;
                        qy = wy * len2 - vy * t;
                        if (qx * qx + qy * qy <= rad2 * len2 * len2) cnt++;
                    } else {
                        if (wx * wx + wy * wy <= rad2) cnt++;
                    }
                }
            }
            if (cnt) aa_pixel(x, y, col, (u32)(cnt * 255 / 16));
        }
    }
}
static void draw_chevron_down(int x, int y, int w, int h, u32 col) {
    int mid = x + w / 2;
    aa_line(x + 1, y, mid, y + h - 1, 2, col);
    aa_line(mid, y + h - 1, x + w - 2, y, 2, col);
}
static int text_width_w(HFONT f, const wchar_t* s, int len) {
    if (len <= 0) return 0;
    HGDIOBJ old = SelectObject(gfx.scratchDC, f);
    SIZE sz;
    GetTextExtentPoint32W(gfx.scratchDC, s, len, &sz);
    SelectObject(gfx.scratchDC, old);
    return sz.cx;
}

static void draw_menu_popup(void) {
    if (!g_menuOpen) return;
    int x, y, w, h;
    menu_popup_rect(g_menuOpen, &x, &y, &w, &h);
    int b = S10(8);
    fill_rect(x - b, y - b, w + 2 * b, h + 2 * b, PX(0x3D, 0x3D, 0x3D));
    fill_rect(x, y, w, h, PX(0x27, 0x27, 0x27));
    int count = 0;
    const MenuItemDef* items = menu_items(g_menuOpen, &count);
    int pad = S(4), rowH = S(30);
    int tx = x + S(12);
    for (int i = 0; i < count; i++) {
        int ry = y + pad + i * rowH;
        if (i == g_menuHover) fill_rect(x + S(4), ry, w - S(8), rowH, PX(0x3D, 0x3D, 0x3D));
        int lx = tx;
        if (items[i].act == A_WORDWRAP || items[i].act == A_STATUSBAR) {
            int checked = (items[i].act == A_WORDWRAP) ? g_wordWrap : g_showStatus;
            if (checked) gdi_text(gfx.ui12, tx, ry + S(7), L"✓", PX(0x60, 0xCD, 0xFF), x, ry, x + w, ry + rowH);
            lx = tx + S(18);
        }
        gdi_text(gfx.ui14, lx, ry + S(5), items[i].label, PX(0xE1, 0xE1, 0xE1), x, ry, x + w, ry + rowH);
        if (items[i].key) {
            int kw = text_width_w(gfx.ui12, items[i].key, (int)wlen(items[i].key));
            gdi_text(gfx.ui12, x + w - S(12) - kw, ry + S(7), items[i].key, PX(0xA6, 0xA6, 0xA6), x, ry, x + w, ry + rowH);
        }
    }
}

static void fill_round_rect(int x, int y, int w, int h, int r, u32 col) {
    if (r < 0) r = 0;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    int x0 = x * 8, y0 = y * 8, x1 = (x + w) * 8, y1 = (y + h) * 8;
    int r8 = r * 8, r2 = r8 * r8;
    for (int py = y - 1; py <= y + h; py++) {
        for (int px = x - 1; px <= x + w; px++) {
            int cnt = 0;
            for (int sy = 0; sy < 4; sy++) {
                int qy = py * 8 + sy * 2 + 1;
                if (qy < y0 || qy >= y1) continue;
                for (int sx = 0; sx < 4; sx++) {
                    int qx = px * 8 + sx * 2 + 1;
                    if (qx < x0 || qx >= x1) continue;
                    int dx = 0, dy = 0;
                    if (qx < x0 + r8) dx = x0 + r8 - qx;
                    else if (qx >= x1 - r8) dx = qx - (x1 - r8);
                    if (qy < y0 + r8) dy = y0 + r8 - qy;
                    else if (qy >= y1 - r8) dy = qy - (y1 - r8);
                    if (dx * dx + dy * dy <= r2) cnt++;
                }
            }
            if (cnt) aa_pixel(px, py, col, (u32)(cnt * 255 / 16));
        }
    }
}

static void draw_scrollbar(void) {
    if (!g_sbActive) return;
    int trackH = g_sbVis * g_lineH;
    if (trackH < 1) return;
    int r = g_sbTrackW / 2;
    fill_round_rect(g_sbTrackX, g_sbTrackY, g_sbTrackW, trackH, r, PX(0x2E, 0x2E, 0x2E));
    u32 thumbCol = (g_sbDragging || g_sbHover) ? PX(0x86, 0x86, 0x86) : PX(0x5C, 0x5C, 0x5C);
    fill_round_rect(g_sbTrackX, g_sbThumbY, g_sbTrackW, g_sbThumbH, r, thumbCol);
}
static void draw_hscrollbar(void) {
    if (!g_hsActive) return;
    int r = g_hsTrackH / 2;
    fill_round_rect(g_hsTrackX, g_hsTrackY, g_hsTrackW, g_hsTrackH, r, PX(0x2E, 0x2E, 0x2E));
    u32 thumbCol = (g_hsDragging || g_hsHover) ? PX(0x86, 0x86, 0x86) : PX(0x5C, 0x5C, 0x5C);
    fill_round_rect(g_hsThumbX, g_hsTrackY, g_hsThumbW, g_hsTrackH, r, thumbCol);
}

static void aa_round_top(int x, int y, int w, int h, int r, u32 col) {
    if (r <= 0) { fill_rect(x, y, w, h, col); return; }
    if (r * 2 > w) r = w / 2;
    if (r > h) r = h;
    int x0 = x * 8, y0 = y * 8, x1 = (x + w) * 8, r8 = r * 8, r2 = r8 * r8;
    for (int py = y; py < y + h; py++) {
        for (int px = x - 1; px <= x + w; px++) {
            int cnt = 0;
            for (int sy = 0; sy < 4; sy++) {
                int qy = py * 8 + sy * 2 + 1;
                if (qy < y0) continue;
                for (int sx = 0; sx < 4; sx++) {
                    int qx = px * 8 + sx * 2 + 1;
                    if (qx < x0 || qx >= x1) continue;
                    int dx = 0, dy = 0;
                    if (qx < x0 + r8) dx = x0 + r8 - qx;
                    else if (qx >= x1 - r8) dx = qx - (x1 - r8);
                    if (qy < y0 + r8) dy = y0 + r8 - qy;
                    if (dx * dx + dy * dy <= r2) cnt++;
                }
            }
            if (cnt) aa_pixel(px, py, col, (u32)(cnt * 255 / 16));
        }
    }
}

static const wchar_t* dlg_btn_labels[3] = { L"Guardar", L"Não guardar", L"Cancelar" };

static void dialog_rects(int* ox, int* oy, int* ow, int* oh, int bx[3], int bw[3], int* by, int* bh) {
    int w = S10(5048);
    if (w > g_contentW - S(16)) w = g_contentW - S(16);
    int h = S10(2570);
    if (h > g_contentH - S(16)) h = g_contentH - S(16);
    int x = g_ox + (g_contentW - w) / 2;
    int y = (g_contentH - h) / 2;
    *ox = x; *oy = y; *ow = w; *oh = h;
    int padX = S(26), gap = S(6), btnH = S(36);
    int innerW = w - 2 * padX - 2 * gap;
    int bwEach = innerW / 3;
    for (int i = 0; i < 3; i++) {
        bw[i] = bwEach;
        bx[i] = x + padX + i * (bwEach + gap);
    }
    *by = y + h - S(38) - btnH;
    *bh = btnH;
}

static int dialog_hit_button(int mx, int my) {
    int x, y, w, h, bx[3], bw[3], by, bh;
    dialog_rects(&x, &y, &w, &h, bx, bw, &by, &bh);
    if (my < by || my >= by + bh) return -1;
    for (int i = 0; i < 3; i++) if (mx >= bx[i] && mx < bx[i] + bw[i]) return i;
    return -1;
}

static int dialog_wrap(HFONT f, const wchar_t* s, int maxW, wchar_t out[4][TITLE_CAP + 80], int maxLines) {
    int lines = 0;
    const wchar_t* p = s;
    while (*p && lines < maxLines) {
        wchar_t cur[TITLE_CAP + 80];
        int cl = 0;
        int lastSpaceBreak = -1;
        while (*p && *p != L'\n') {
            if (*p == L' ') { lastSpaceBreak = cl; p++; if (cl == 0) continue; }
            const wchar_t* ws = p;
            while (*p && *p != L' ' && *p != L'\n') p++;
            int wl = (int)(p - ws);
            wchar_t cand[TITLE_CAP + 80];
            int cn = 0;
            for (int i = 0; i < cl; i++) cand[cn++] = cur[i];
            if (cl > 0) cand[cn++] = L' ';
            for (int i = 0; i < wl && cn < TITLE_CAP + 78; i++) cand[cn++] = ws[i];
            cand[cn] = 0;
            if (cl > 0 && text_width_w(f, cand, cn) > maxW) {
                cur[cl] = 0;
                for (int i = 0; i <= cl; i++) out[lines][i] = cur[i];
                lines++;
                cl = 0;
                if (lines >= maxLines) break;
                for (int i = 0; i < wl && cl < TITLE_CAP + 78; i++) cur[cl++] = ws[i];
            } else {
                if (cl > 0 && cl < TITLE_CAP + 78) cur[cl++] = L' ';
                for (int i = 0; i < wl && cl < TITLE_CAP + 78; i++) cur[cl++] = ws[i];
            }
        }
        if (cl > 0 && lines < maxLines) {
            cur[cl] = 0;
            for (int i = 0; i <= cl; i++) out[lines][i] = cur[i];
            lines++;
        } else if (cl == 0 && *p == L'\n') {
            out[lines][0] = 0; lines++;
        }
        if (*p == L'\n') p++;
        (void)lastSpaceBreak;
    }
    return lines;
}

static void draw_dialog(void) {
    int W = g_width, H = g_height;
    /* smoke layer */
    u32 inv = 255 - 102;
    for (int i = 0; i < W * H; i++) {
        u32 p = gfx.bits[i];
        u32 r = (p >> 16) & 0xFF, g = (p >> 8) & 0xFF, b = p & 0xFF;
        r = (r * inv) / 255; g = (g * inv) / 255; b = (b * inv) / 255;
        gfx.bits[i] = (r << 16) | (g << 8) | b;
    }
    int x, y, w, h, bx[3], bw[3], by, bh;
    dialog_rects(&x, &y, &w, &h, bx, bw, &by, &bh);
    int rad = S10(50);
    fill_round_rect(x - 1, y - 1, w + 2, h + 2, rad + 1, PX(0x3D, 0x3D, 0x3D));
    fill_round_rect(x, y, w, h, rad, PX(0x27, 0x27, 0x27));
    int padX = S(26);
    gdi_text(gfx.ui20semi, x + padX, y + S(27), L"Bloco de notas", PX(0xFF, 0xFF, 0xFF), x, y, x + w, y + h);
    wchar_t msg[TITLE_CAP + 160]; int mn = 0;
    wappend(msg, &mn, L"Pretende guardar as alterações efetuadas em ");
    for (const wchar_t* q = g_dlgName; *q && mn < TITLE_CAP + 130; q++) msg[mn++] = *q;
    msg[mn++] = L'?'; msg[mn] = 0;
    wchar_t lines[4][TITLE_CAP + 80];
    int nl = dialog_wrap(gfx.ui14, msg, w - padX - S(20), lines, 4);
    int lineH = S(22);
    int my = y + S(79);
    for (int i = 0; i < nl; i++) {
        gdi_text(gfx.ui14, x + padX, my, lines[i], PX(0xF0, 0xF0, 0xF0), x, y, x + w, y + h);
        my += lineH;
    }
    for (int i = 0; i < 3; i++) {
        u32 bg = (i == 0) ? PX(0x60, 0xCD, 0xFF) : PX(0x33, 0x33, 0x33);
        u32 fg = (i == 0) ? PX(0x00, 0x00, 0x00) : PX(0xFF, 0xFF, 0xFF);
        int hot = (g_dlgHover >= 0) ? (i == g_dlgHover) : (i == g_dlgFocus);
        if (hot) {
            bg = (i == 0) ? PX(0x7C, 0xD6, 0xFF) : PX(0x3D, 0x3D, 0x3D);
        }
        fill_round_rect(bx[i], by, bw[i], bh, S(4), bg);
        int tw = text_width_w(gfx.ui16, dlg_btn_labels[i], (int)wlen(dlg_btn_labels[i]));
        int tx = bx[i] + (bw[i] - tw) / 2;
        gdi_text(gfx.ui16, tx, by + S(8), dlg_btn_labels[i], fg, bx[i], by, bx[i] + bw[i], by + bh);
    }
}

#define FB_FINDNEXT 0
#define FB_FINDPREV 1
#define FB_REPLACE 2
#define FB_REPLACEALL 3

typedef struct FindLayout {
    int barX, barY, barW, barH;
    int in1[4];
    int in2[4];
    int btn[4][4];
    int btnCount;
    int check[4];
    int close[4];
    int btnIds[4];
} FindLayout;

static void find_click_label(int id, const wchar_t** out) {
    switch (id) {
    case FB_FINDNEXT: *out = g_findMode == 2 ? L"Seguinte" : L"Localizar seguinte"; break;
    case FB_FINDPREV: *out = L"Anterior"; break;
    case FB_REPLACE: *out = L"Substituir"; break;
    case FB_REPLACEALL: *out = L"Substituir tudo"; break;
    default: *out = L""; break;
    }
}

static void find_layout(FindLayout* fl) {
    memset(fl, 0, sizeof(*fl));
    fl->barX = g_ox;
    fl->barY = g_menuY + g_menuH;
    fl->barW = g_contentW;
    fl->barH = S(40);
    int pad = S(10), gap = S(6);
    int inH = S(28);
    int y = fl->barY + (fl->barH - inH) / 2;
    int x = fl->barX + pad;
    int w1 = g_findMode == 2 ? S(120) : S(190);
    fl->in1[0] = x; fl->in1[1] = y; fl->in1[2] = w1; fl->in1[3] = inH;
    x += w1 + gap;
    if (g_findMode == 2) {
        int w2 = S(110);
        fl->in2[0] = x; fl->in2[1] = y; fl->in2[2] = w2; fl->in2[3] = inH;
        x += w2 + gap;
    }
    fl->btnCount = 0;
    int ids[4]; int nids = 0;
    if (g_findMode == 2) {
        ids[nids++] = FB_FINDNEXT;
        ids[nids++] = FB_REPLACE;
        ids[nids++] = FB_REPLACEALL;
    } else {
        ids[nids++] = FB_FINDNEXT;
        ids[nids++] = FB_FINDPREV;
    }
    for (int i = 0; i < nids; i++) {
        const wchar_t* lab; find_click_label(ids[i], &lab);
        int tw = text_width_w(gfx.ui12, lab, (int)wlen(lab));
        int bw = tw + S(16);
        if (bw < S(52)) bw = S(52);
        int b = fl->btnCount++;
        fl->btnIds[b] = ids[i];
        fl->btn[b][0] = x; fl->btn[b][1] = y; fl->btn[b][2] = bw; fl->btn[b][3] = inH;
        x += bw + gap;
    }
    // Aa toggle
    fl->check[0] = x; fl->check[1] = y; fl->check[2] = S(28); fl->check[3] = inH;
    x += S(28) + gap;
    fl->close[0] = x; fl->close[1] = y; fl->close[2] = S(26); fl->close[3] = inH;
}

static int find_hit_rect(const int r[4], int mx, int my) {
    return mx >= r[0] && mx < r[0] + r[2] && my >= r[1] && my < r[1] + r[3];
}

static int find_hit_control(int mx, int my) {
    if (g_findMode == 0) return -1;
    FindLayout fl; find_layout(&fl);
    if (find_hit_rect(fl.in1, mx, my)) return 100;
    if (g_findMode == 2 && find_hit_rect(fl.in2, mx, my)) return 101;
    for (int i = 0; i < fl.btnCount; i++) if (find_hit_rect(fl.btn[i], mx, my)) return i;
    if (find_hit_rect(fl.check, mx, my)) return 102;
    if (find_hit_rect(fl.close, mx, my)) return 103;
    return -1;
}

static void draw_findbar(void) {
    if (g_findMode == 0) return;
    FindLayout fl; find_layout(&fl);
    fill_rect(fl.barX, fl.barY, fl.barW, fl.barH, PX(0x27, 0x27, 0x27));
    fill_rect(fl.barX, fl.barY + fl.barH - 1, fl.barW, 1, PX(0x20, 0x20, 0x20));
    /* inputs */
    for (int f = 0; f < (g_findMode == 2 ? 2 : 1); f++) {
        int* r = f == 0 ? fl.in1 : fl.in2;
        int focused = (g_findFocus == f);
        fill_round_rect(r[0] - 1, r[1] - 1, r[2] + 2, r[3] + 2, S(4),
                        focused ? PX(0x60, 0xCD, 0xFF) : PX(0x3D, 0x3D, 0x3D));
        fill_round_rect(r[0], r[1], r[2], r[3], S(3), PX(0x1F, 0x1F, 0x1F));
        wchar_t* txt = f == 0 ? g_findText : g_replaceText;
        int len = f == 0 ? g_findLen : g_replaceLen;
        int tx = r[0] + S(7);
        int ty = r[1] + S(5);
        if (focused) {
            int cur = f == 0 ? g_findCursor : g_replaceCursor;
            int anc = f == 0 ? g_findAnchor : g_replaceAnchor;
            if (cur < 0) cur = 0;
            if (cur > len) cur = len;
            if (anc < 0) anc = 0;
            if (anc > len) anc = len;
            if (anc != cur) {
                int a = anc < cur ? anc : cur;
                int b = anc < cur ? cur : anc;
                int sx1 = tx + (a > 0 ? text_width_w(gfx.ui12, txt, a) : 0);
                int sx2 = tx + text_width_w(gfx.ui12, txt, b);
                int rr = r[0] + r[2] - S(4);
                if (sx2 > rr) sx2 = rr;
                if (sx2 > sx1) fill_rect(sx1, r[1] + S(4), sx2 - sx1, S(20), PX(0x26, 0x4F, 0x78));
            }
        }
        if (len > 0) {
            gdi_text_w(gfx.ui12, tx, ty, txt, len, PX(0xFF, 0xFF, 0xFF), r[0], r[1], r[0] + r[2], r[1] + r[3]);
        } else {
            gdi_text(gfx.ui12, tx, ty, f == 0 ? L"Localizar" : L"Substituir", PX(0x90, 0x90, 0x90), r[0], r[1], r[0] + r[2], r[1] + r[3]);
        }
        if (focused) {
            int cur = f == 0 ? g_findCursor : g_replaceCursor;
            if (cur < 0) cur = 0;
            if (cur > len) cur = len;
            int tw = cur > 0 ? text_width_w(gfx.ui12, txt, cur) : 0;
            int cx = tx + tw;
            if (cx > r[0] + r[2] - S(4)) cx = r[0] + r[2] - S(4);
            fill_rect(cx, r[1] + S(5), 1, S(18), PX(0xFF, 0xFF, 0xFF));
        }
    }
    /* buttons */
    for (int i = 0; i < fl.btnCount; i++) {
        const wchar_t* lab; find_click_label(fl.btnIds[i], &lab);
        u32 bg = PX(0x33, 0x33, 0x33);
        if (g_findHover == i) bg = PX(0x3D, 0x3D, 0x3D);
        fill_round_rect(fl.btn[i][0], fl.btn[i][1], fl.btn[i][2], fl.btn[i][3], S(4), bg);
        int tw = text_width_w(gfx.ui12, lab, (int)wlen(lab));
        gdi_text(gfx.ui12, fl.btn[i][0] + (fl.btn[i][2] - tw) / 2, fl.btn[i][1] + S(5), lab, PX(0xFF, 0xFF, 0xFF),
                 fl.btn[i][0], fl.btn[i][1], fl.btn[i][0] + fl.btn[i][2], fl.btn[i][1] + fl.btn[i][3]);
    }
    /* Aa toggle */
    u32 cbg = g_findMatchCase ? PX(0x60, 0xCD, 0xFF) : PX(0x33, 0x33, 0x33);
    if (g_findHover == 102) cbg = g_findMatchCase ? PX(0x7C, 0xD6, 0xFF) : PX(0x3D, 0x3D, 0x3D);
    fill_round_rect(fl.check[0], fl.check[1], fl.check[2], fl.check[3], S(4), cbg);
    u32 cfg = g_findMatchCase ? PX(0, 0, 0) : PX(0xFF, 0xFF, 0xFF);
    gdi_text(gfx.ui12, fl.check[0] + S(6), fl.check[1] + S(5), L"Aa", cfg, fl.check[0], fl.check[1], fl.check[0] + fl.check[2], fl.check[1] + fl.check[3]);
    /* close X */
    u32 xbg = g_findHover == 103 ? PX(0x3D, 0x3D, 0x3D) : PX(0x27, 0x27, 0x27);
    fill_round_rect(fl.close[0], fl.close[1], fl.close[2], fl.close[3], S(4), xbg);
    int cx = fl.close[0] + fl.close[2] / 2, cy = fl.close[1] + fl.close[3] / 2;
    int xr = S(5);
    aa_line(cx - xr, cy - xr, cx + xr, cy + xr, S(2), PX(0xE1, 0xE1, 0xE1));
    aa_line(cx + xr, cy - xr, cx - xr, cy + xr, S(2), PX(0xE1, 0xE1, 0xE1));
}

static int ask_save_changes_panel(const wchar_t* tabTitle) {
    wcopy(g_dlgName, tabTitle, TITLE_CAP);
    g_dlgActive = 1;
    g_dlgResult = 0;
    g_dlgHover = -1;
    g_dlgFocus = 0;
    redraw();
    UpdateWindow(g_hwnd);
    MSG msg;
    while (g_dlgResult == 0) {
        if (GetMessageW(&msg, 0, 0, 0) <= 0) {
            PostQuitMessage((int)msg.wParam);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    int r = g_dlgResult ? g_dlgResult : IDCANCEL;
    g_dlgActive = 0;
    g_dlgHover = -1;
    redraw();
    return r;
}

static void render_frame(void) {
    if (!gfx.bits) return;
    int W = g_width, H = g_height, ox = g_ox;
    u32 cBg = PX(0x20, 0x20, 0x20);
    u32 cBar = PX(0x27, 0x27, 0x27);
    u32 cEditor = PX(0x27, 0x27, 0x27);
    u32 cText = PX(0xFF, 0xFF, 0xFF);
    u32 cSoft = PX(0xE1, 0xE1, 0xE1);
    u32 cInactive = PX(0xCC, 0xCC, 0xCC);
    u32 cStatus = PX(0xCF, 0xCF, 0xCF);
    u32 cSep = PX(0x3D, 0x3D, 0x3D);
    u32 cSel = PX(0x26, 0x4F, 0x78);

    fill_rect(0, 0, W, H, cBg);
    fill_rect(ox, 0, g_contentW, g_titleH, cBg);
    fill_rect(ox, g_menuY, g_contentW, g_menuH, cBar);
    fill_rect(ox, g_editorTop, g_contentW, g_editorBottom - g_editorTop, cEditor);
    fill_rect(ox, g_statusTop, g_contentW, g_statusH, cBar);

    /* title/tab strip */
    int vpL = tab_viewport_l();
    int vpR = tab_viewport_r();
    int overflow = tab_overflow();
    int tabW = g_tabW;
    int tabTextY = S10(176) - 2; /* calibrated to reference ink row */
    for (int i = 0; i < g_tabCount; i++) {
        int cx = tab_cell_x(i);
        if (cx + tabW < vpL) continue;
        if (cx > vpR) break;
        Tab* t = &g_tabs[i];
        int active = (i == g_active);
        if (active) {
            int bx = cx + S10(16);
            int bw = tabW - S10(16);
            if (bx < vpL) { bw -= (vpL - bx); bx = vpL; }
            if (bx + bw > vpR) bw = vpR - bx;
            int top = S10(112);
            aa_round_top(bx, top, bw, g_titleH - top, S10(48), cBar);
        } else {
            if (i + 1 < g_tabCount && i + 1 != g_active && i != g_active) {
                int sepX = cx + tabW;
                if (sepX >= vpL && sepX < vpR)
                    fill_rect(sepX, S10(176), S10(8), S10(160), PX(0x32, 0x32, 0x32));
            }
        }
        wchar_t tbuf[TITLE_CAP + 2];
        int tl = 0;
        for (const wchar_t* p = t->title; *p && tl < TITLE_CAP; p++) tbuf[tl++] = *p;
        HFONT f = active ? gfx.ui14semi : gfx.ui12;
        u32 fg = active ? cText : cInactive;
        int tx = cx + S10(96);
        int clipL = vpL, clipR = vpR;
        int titleW = active ? (t->dirty ? S10(336) : (tabW - S10(96) - S(16))) : S10(656);
        if (titleW < 8) titleW = 8;
        /* ellipsize cleanly instead of slicing a glyph */
        if (text_width_w(f, tbuf, tl) > titleW) {
            int wEll = text_width_w(f, L"…", 1);
            while (tl > 0 && text_width_w(f, tbuf, tl) + wEll > titleW) tl--;
            tbuf[tl++] = L'…';
        }
        int c2 = tx + titleW;
        if (c2 < clipR) clipR = c2;
        if (clipR < clipL) clipR = clipL;
        gdi_text_w(f, tx, tabTextY, tbuf, tl, fg, clipL, 0, clipR, g_titleH);
        if (active && t->dirty) {
            aa_circle(cx + S10(600), S10(258), 3, PX(0x9F, 0x9F, 0x9F));
        } else if (active) {
            int xcx = cx + tabW - S(12);
            int xcy = S10(258);
            int xh = S(3);
            int xth = R(2);
            if (xth < 2) xth = 2;
            aa_line(xcx - xh, xcy - xh, xcx + xh, xcy + xh, xth, cInactive);
            aa_line(xcx + xh, xcy - xh, xcx - xh, xcy + xh, xth, cInactive);
        }
    }
    if (overflow) {
        int cwCover = tab_cover_w();
        fill_rect(vpL, S10(96), cwCover, S10(320), cBg);
        fill_rect(vpR - cwCover, S10(96), cwCover, S10(320), cBg);
        draw_triangle(ox + S10(624), S10(240), S10(72), S10(80), 0, cInactive);
        draw_triangle(ox + S10(3848), S10(240), S10(64), S10(80), 1, cInactive);
    }
    /* add tab plus */
    int plusCx = ox + S10(4304);
    int plusCy = R(34);
    int plusArm = R(7);
    int plusTh = S(2);
    if (plusTh < 2) plusTh = 2;
    aa_line(plusCx - plusArm, plusCy, plusCx + plusArm, plusCy, plusTh, cSoft);
    aa_line(plusCx, plusCy - plusArm, plusCx, plusCy + plusArm, plusTh, cSoft);

    /* title icon */
    if (gfx.icon20)
        DrawIconEx(gfx.memDC, ox + S10(152), S10(176), gfx.icon20, S(16), S(16), 0, 0, DI_NORMAL);

    /* caption buttons */
    int activeWin = (GetForegroundWindow() == g_hwnd);
    u32 capCol = activeWin ? PX(0xE1, 0xE1, 0xE1) : PX(0x79, 0x79, 0x79);
    int capY = R(18);
    fill_rect(ox + R(629), capY, R(12), R(1), capCol);
    fill_rect(ox + R(687), capY - R(5), R(12), R(1), capCol);
    fill_rect(ox + R(687), capY + R(6), R(12), R(1), capCol);
    fill_rect(ox + R(687), capY - R(5), R(1), R(12), capCol);
    fill_rect(ox + R(698), capY - R(5), R(1), R(12), capCol);
    for (int d = 0; d < R(12); d++) {
        fill_rect(ox + R(746) + d, capY - R(5) + d, R(1), R(1), capCol);
        fill_rect(ox + R(757) - d, capY - R(5) + d, R(1), R(1), capCol);
    }

    /* menu bar */
    int menuYText = g_menuY + S(9) - 2;
    gdi_text(gfx.ui14, ox + S10(144), menuYText, L"Ficheiro", cSoft, ox, g_menuY, ox + g_contentW, g_editorTop);
    gdi_text(gfx.ui14, ox + S10(912), menuYText, L"Editar", cSoft, ox, g_menuY, ox + g_contentW, g_editorTop);
    gdi_text(gfx.ui14, ox + S10(1552), menuYText, L"Ver", cSoft, ox, g_menuY, ox + g_contentW, g_editorTop);
    gdi_text(gfx.ui14semi, ox + S10(2288) - 1, menuYText - S(3) + 1, L"H1", cSoft, ox, g_menuY, ox + g_contentW, g_editorTop);
    int tby = R(68);
    draw_chevron_down(ox + R(317), tby, R(11), R(5), cSoft);
    /* list icon (antialiased) */
    for (int r = 0; r < 3; r++) {
        int yy = R(65) + (r == 0 ? 0 : (r == 1 ? R(5) : R(9)));
        aa_circle(ox + R(359), yy + 1, R(1), cSoft);
        fill_rect(ox + R(363), yy, R(13), R(2), cSoft);
    }
    draw_chevron_down(ox + R(388), tby, R(11), R(5), cSoft);
    gdi_text(gfx.ui18semi, ox + R(427), menuYText - 6, L"B", PX(0x99, 0xEB, 0xFF), ox, g_menuY, ox + g_contentW, g_editorTop);
    /* italic I with top/bottom bars + AA slanted stem */
    fill_rect(ox + R(472), R(64), R(10), R(2), cSoft);
    fill_rect(ox + R(468), R(78), R(10), R(2), cSoft);
    aa_line(ox + R(477), R(66), ox + R(473), R(78), R(2), cSoft);
    aa_circle(ox + R(509), R(72), R(1), cSoft);
    aa_circle(ox + R(515), R(72), R(1), cSoft);
    aa_circle(ox + R(521), R(72), R(1), cSoft);

    /* editor */
    int padL = ox + S10(168);
    Tab* t = g_tabCount > 0 ? &g_tabs[g_active] : 0;
    if (t && t->loaded) scrollbar_refresh(t); else scrollbar_refresh(0);
    if (t && t->loaded) {
        u32 lineStart = t->topOffset;
        if (lineStart > t->pt.total) lineStart = 0;
        int y = g_editorTop + S(16) - 1;
        u32 selA = t->anchor, selC = t->caret;
        u32 selS = selA < selC ? selA : selC;
        u32 selE = selA < selC ? selC : selA;
        static u8 line[LINE_BUF];
        int yLimit = g_editorTop + S(16) - 1 + count_visible_lines() * g_lineH;
        int guard = 0;
        while (y < yLimit && guard++ < 100000) {
            u32 outLen = 0, lineBytes = 0, next = t->pt.total;
            pt_next_line(&t->pt, lineStart, line, LINE_BUF - 8, &outLen, &lineBytes, &next);
            u32 lineEnd = lineStart + lineBytes;
            u32 rawLen = outLen;
            if (rawLen > 0 && line[rawLen - 1] == '\r') rawLen--;
            static u8 disp[LINE_BUF];
            u32 dl = 0;
            u32 col = 0;
            for (u32 i = 0; i < rawLen && dl + 8 < sizeof(disp); i++) {
                u8 ch = line[i];
                if (ch == '\t') {
                    u32 to = 8 - (col & 7);
                    while (to-- && dl < sizeof(disp)) { disp[dl++] = ' '; col++; }
                } else { disp[dl++] = ch; col++; }
            }
            if (g_wordWrap) {
                static u32 starts[WRAP_CHUNKS], lens[WRAP_CHUNKS];
                int rows = wrap_chunks_disp(disp, dl, starts, lens, WRAP_CHUNKS);
                int firstRow = (lineStart == t->topOffset) ? (int)t->topWrapRow : 0;
                if (firstRow >= rows) firstRow = rows - 1;
                if (firstRow < 0) firstRow = 0;
                int hasCaret = (t->caret >= lineStart && t->caret <= lineStart + rawLen);
                u32 caretVisCol = 0;
                if (hasCaret) {
                    u32 ro = t->caret - lineStart;
                    if (ro > rawLen) ro = rawLen;
                    caretVisCol = raw_to_vis_col(line, rawLen, ro);
                }
                int caretChunk = -1;
                if (hasCaret) {
                    for (int r = 0; r < rows; r++) {
                        if (caretVisCol >= starts[r] && caretVisCol <= starts[r] + lens[r]) caretChunk = r;
                    }
                }
                for (int r = firstRow; r < rows && y < yLimit; r++) {
                    u32 start = starts[r];
                    u32 clen = lens[r];
                    u32 bg = cEditor;
                    if (selS != selE && selS < lineStart + rawLen + 1 && selE > lineStart) {
                        u32 rs = selS > lineStart ? selS - lineStart : 0;
                        u32 re = selE > lineStart ? selE - lineStart : 0;
                        if (rs > rawLen) rs = rawLen;
                        if (re > rawLen) re = rawLen;
                        u32 vs = raw_to_vis_col(line, rawLen, rs);
                        u32 ve = raw_to_vis_col(line, rawLen, re);
                        if (ve > start && vs < start + clen) {
                            u32 a = vs > start ? vs : start;
                            u32 b = ve < start + clen ? ve : start + clen;
                            if (b > a) {
                                fill_rect(padL + (int)(a - start) * g_cw, y, (int)(b - a) * g_cw, g_lineH, cSel);
                                if (a == start && b == start + clen) bg = cSel;
                            }
                        }
                    }
                    draw_text(padL, y, disp + start, clen, cText, bg, ox + g_contentW - S(14));
                    if (hasCaret && caretChunk == r && g_focused && g_caretOn && !g_dlgActive) {
                        int cxp = padL + (int)(caretVisCol - start) * g_cw;
                        fill_rect(cxp, y + gfx.glyphTop, 1, gfx.caretH, cText);
                    }
                    y += g_lineH;
                }
            } else {
                int rightClip = ox + g_contentW - S(14);
                int baseX = padL - (int)t->hOffsetCol * g_cw;
                if (selS != selE && selS < lineStart + rawLen + 1 && selE > lineStart) {
                    u32 a = selS > lineStart ? selS : lineStart;
                    u32 b = selE < lineStart + rawLen + 1 ? selE : lineStart + rawLen;
                    if (b > a) {
                        u32 ra = a > lineStart ? a - lineStart : 0;
                        u32 rb = b > lineStart ? b - lineStart : 0;
                        if (ra > rawLen) ra = rawLen;
                        if (rb > rawLen) rb = rawLen;
                        u32 vs = raw_to_vis_col(line, rawLen, ra);
                        u32 ve = raw_to_vis_col(line, rawLen, rb);
                        int cx1 = baseX + (int)vs * g_cw;
                        int cx2 = baseX + (int)ve * g_cw;
                        int l = cx1 > padL ? cx1 : padL;
                        int r = cx2 < rightClip ? cx2 : rightClip;
                        if (r > l) fill_rect(l, y, r - l, g_lineH, cSel);
                    }
                }
                draw_text_range(baseX, y, disp, dl, cText, cEditor, padL, rightClip);
                if (t->caret >= lineStart && t->caret <= lineStart + rawLen && g_focused && g_caretOn && !g_dlgActive) {
                    int cxp = baseX;
                    if (t->caret > lineStart) {
                        u32 ro = t->caret - lineStart;
                        if (ro > rawLen) ro = rawLen;
                        cxp = baseX + (int)raw_to_vis_col(line, rawLen, ro) * g_cw;
                    }
                    if (cxp >= padL && cxp < rightClip)
                        fill_rect(cxp, y + gfx.glyphTop, 1, gfx.caretH, cText);
                }
                y += g_lineH;
            }
            if (next >= t->pt.total) break;
            if (next <= lineStart) break;
            lineStart = next;
        }
    }

    draw_scrollbar();
    draw_hscrollbar();

    /* status bar */
    int stTop = g_statusTop;
    int stTextY = g_statusTop + S10(88) - 1;
    if (g_showStatus) {
    fill_rect(ox + S10(960), stTop + S10(80), 1, S10(160), cSep);
    fill_rect(ox + S10(2088), stTop + S10(80), 1, S10(160), cSep);
    fill_rect(ox + S10(3232), stTop + S10(80), 1, S10(160), cSep);
    fill_rect(ox + S10(3912), stTop + S10(80), 1, S10(160), cSep);
    fill_rect(ox + S10(5048), stTop + S10(80), 1, S10(160), cSep);
    if (t) {
        int line = 1, col = 1; u32 chars = 0;
        if (t->loaded) status_strings(t, &line, &col, &chars);
        wchar_t sbuf[160]; int bn = 0;
        wappend(sbuf, &bn, L"Ln "); wappend_int(sbuf, &bn, line);
        wappend(sbuf, &bn, L", Col "); wappend_int(sbuf, &bn, col);
        gdi_text_w(gfx.ui12, ox + S10(224), stTextY, sbuf, bn, cStatus, ox, stTop, ox + g_contentW, g_editorBottom + g_statusH + 4);
        bn = 0; wappend_int(sbuf, &bn, (int)chars); wappend(sbuf, &bn, L" carateres");
        gdi_text_w(gfx.ui12, ox + S10(1048), stTextY, sbuf, bn, cStatus, ox, stTop, ox + g_contentW, g_editorBottom + g_statusH + 4);
        gdi_text(gfx.ui12bold, ox + S10(2184), stTextY, L"AA", cStatus, ox, stTop, ox + g_contentW, g_editorBottom + g_statusH + 4);
        gdi_text(gfx.ui12, ox + S10(2384), stTextY, t->formatted ? L"Formatado" : L"Texto simples", cStatus, ox, stTop, ox + g_contentW, g_editorBottom + g_statusH + 4);
        wchar_t zbuf[16]; int zn = 0;
        wappend_int(zbuf, &zn, g_zoom); wappend(zbuf, &zn, L"%");
        gdi_text_w(gfx.ui12, ox + S10(3344) + 1, stTextY, zbuf, zn, cStatus, ox, stTop, ox + g_contentW, g_editorBottom + g_statusH + 4);
        const wchar_t* nls = L"Windows (CRLF)";
        if (t->newline == 2) nls = L"Macintosh (CR)";
        else if (t->newline == 3) nls = L"Unix (LF)";
        gdi_text(gfx.ui12, ox + S10(4024) + 1, stTextY, nls, cStatus, ox, stTop, ox + g_contentW, g_editorBottom + g_statusH + 4);
        gdi_text(gfx.ui12, ox + S10(5160) + 1, stTextY, enc_label(t->enc), cStatus, ox, stTop, ox + g_contentW, g_editorBottom + g_statusH + 4);
    }
    }
    draw_findbar();
    draw_menu_popup();
    if (g_dlgActive) draw_dialog();
    GdiFlush();
}

static void ensure_caret_visible_and_redraw(void) {
    Tab* t = &g_tabs[g_active];
    scroll_to_caret(t);
    schedule_session_save();
    redraw();
}

static void set_caret(Tab* t, u32 pos, int extend) {
    if (pos > t->pt.total) pos = t->pt.total;
    t->caret = pos;
    if (!extend) t->anchor = pos;
    ensure_caret_visible_and_redraw();
}

static u32 clamp_pos(Tab* t, u32 p) { return p > t->pt.total ? t->pt.total : p; }

static void insert_utf8(Tab* t, const u8* s, u32 n, int coalesce) {
    if (t->anchor != t->caret) {
        u32 a = t->anchor < t->caret ? t->anchor : t->caret;
        u32 c = t->anchor < t->caret ? t->caret : t->anchor;
        delete_selection(t);
        t->anchor = a; t->caret = a;
    }
    u32 pos = clamp_pos(t, t->caret);
    tab_edit(t, pos, 0, s, n, coalesce);
    ensure_caret_visible_and_redraw();
}

static void insert_datetime(Tab* t) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t tbuf[64], dbuf[64];
    tbuf[0] = 0; dbuf[0] = 0;
    int tn = GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &st, 0, tbuf, 64);
    int dn = GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &st, 0, dbuf, 64, 0);
    wchar_t out[160];
    int n = 0;
    if (tn > 0) {
        for (int i = 0; i < tn && n < 150; i++) out[n++] = tbuf[i];
    }
    if (tn > 0 && dn > 0 && n < 150) out[n++] = L' ';
    if (dn > 0) {
        for (int i = 0; i < dn && n < 150; i++) out[n++] = dbuf[i];
    }
    if (n <= 0) return;
    int bytes = WideCharToMultiByte(CP_UTF8, 0, out, n, 0, 0, 0, 0);
    if (bytes <= 0) return;
    u8* u = (u8*)xalloc((size_t)bytes);
    WideCharToMultiByte(CP_UTF8, 0, out, n, (char*)u, bytes, 0, 0);
    insert_utf8(t, u, (u32)bytes, 0);
    xfree(u);
}

static void insert_wchar(Tab* t, wchar_t wc) {
    u8 buf[4]; u32 n = 0;
    if (wc == L'\r') {
        if (t->newline == 3) buf[0] = '\n', n = 1;
        else if (t->newline == 2) buf[0] = '\r', n = 1;
        else { buf[0] = '\r'; buf[1] = '\n'; n = 2; }
    } else if (wc == L'\t') { buf[0] = '\t'; n = 1; }
    else if (wc < 0x80) { buf[0] = (u8)wc; n = 1; }
    else { n = utf8_encode((u32)wc, buf); }
    insert_utf8(t, buf, n, n == 1 && wc >= 32 && wc != L'\t');
}

static void backspace(Tab* t) {
    if (t->anchor != t->caret) { delete_selection(t); ensure_caret_visible_and_redraw(); return; }
    if (t->caret == 0) return;
    u32 pos = t->caret;
    u32 p = pos - 1;
    /* UTF-8 continuation */
    while (p > 0 && (pt_byte_at(t, p) & 0xC0) == 0x80) p--;
    tab_edit(t, p, pos - p, 0, 0, 0);
    ensure_caret_visible_and_redraw();
}
static void delete_forward(Tab* t) {
    if (t->anchor != t->caret) { delete_selection(t); ensure_caret_visible_and_redraw(); return; }
    if (t->caret >= t->pt.total) return;
    u32 pos = t->caret;
    u32 p = pos + 1;
    while (p < t->pt.total && (pt_byte_at(t, p) & 0xC0) == 0x80) p++;
    tab_edit(t, pos, p - pos, 0, 0, 0);
    ensure_caret_visible_and_redraw();
}

static int char_is_word(u8 c) {
    return c == '_' || (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
           (c >= 'a' && c <= 'z') || c >= 0x80;
}
static u32 prev_char_pos(Tab* t, u32 pos) {
    if (pos == 0) return 0;
    u32 p = pos - 1;
    while (p > 0 && (pt_byte_at(t, p) & 0xC0) == 0x80) p--;
    return p;
}
static u32 next_char_pos(Tab* t, u32 pos) {
    if (pos >= t->pt.total) return t->pt.total;
    u32 p = pos + 1;
    while (p < t->pt.total && (pt_byte_at(t, p) & 0xC0) == 0x80) p++;
    return p;
}
static u32 word_left_pos(Tab* t, u32 pos) {
    u32 p = clamp_pos(t, pos);
    while (p > 0) {
        u32 q = prev_char_pos(t, p);
        if (char_is_word(pt_byte_at(t, q))) break;
        p = q;
    }
    while (p > 0) {
        u32 q = prev_char_pos(t, p);
        if (!char_is_word(pt_byte_at(t, q))) break;
        p = q;
    }
    return p;
}
static u32 word_right_pos(Tab* t, u32 pos) {
    u32 p = clamp_pos(t, pos);
    if (p < t->pt.total && char_is_word(pt_byte_at(t, p))) {
        while (p < t->pt.total && char_is_word(pt_byte_at(t, p))) p = next_char_pos(t, p);
    }
    while (p < t->pt.total && !char_is_word(pt_byte_at(t, p))) p = next_char_pos(t, p);
    return p;
}
static void move_word_left_right(Tab* t, int dir, int extend) {
    if (!extend && t->anchor != t->caret) {
        u32 pos = dir < 0 ? (t->anchor < t->caret ? t->anchor : t->caret)
                          : (t->anchor < t->caret ? t->caret : t->anchor);
        set_caret(t, pos, 0);
        return;
    }
    u32 pos = dir < 0 ? word_left_pos(t, t->caret) : word_right_pos(t, t->caret);
    set_caret(t, pos, extend);
}
static void delete_word_left(Tab* t) {
    if (t->anchor != t->caret) { delete_selection(t); ensure_caret_visible_and_redraw(); return; }
    u32 pos = clamp_pos(t, t->caret);
    u32 target = word_left_pos(t, pos);
    if (target >= pos) return;
    tab_edit(t, target, pos - target, 0, 0, 0);
    ensure_caret_visible_and_redraw();
}
static void delete_word_right(Tab* t) {
    if (t->anchor != t->caret) { delete_selection(t); ensure_caret_visible_and_redraw(); return; }
    u32 pos = clamp_pos(t, t->caret);
    u32 target = word_right_pos(t, pos);
    if (target <= pos) return;
    tab_edit(t, pos, target - pos, 0, 0, 0);
    ensure_caret_visible_and_redraw();
}

static void move_left_right(Tab* t, int dir, int extend) {
    if (!extend && t->anchor != t->caret) {
        u32 pos = dir < 0 ? (t->anchor < t->caret ? t->anchor : t->caret) : (t->anchor < t->caret ? t->caret : t->anchor);
        set_caret(t, pos, 0); return;
    }
    if (dir < 0) {
        if (t->caret == 0) return;
        u32 p = t->caret - 1;
        while (p > 0 && (pt_byte_at(t, p) & 0xC0) == 0x80) p--;
        set_caret(t, p, extend);
    } else {
        if (t->caret >= t->pt.total) return;
        u32 p = t->caret + 1;
        while (p < t->pt.total && (pt_byte_at(t, p) & 0xC0) == 0x80) p++;
        set_caret(t, p, extend);
    }
}

static u32 pt_byte_at(Tab* t, u32 pos) {
    if (pos >= t->pt.total) return 0;
    u8 b = 0; pt_copy(&t->pt, pos, 1, &b); return b;
}

static void move_line_visual(Tab* t, int dir, int extend) {
    u32 lineStart = pt_line_start(&t->pt, t->caret);
    static u8 line[LINE_BUF], disp[LINE_BUF];
    static u32 starts[WRAP_CHUNKS], lens[WRAP_CHUNKS];
    int rows = 0; u32 rawLen = 0, next = t->pt.total, dl = 0;
    line_wrap_load(t, lineStart, line, disp, starts, lens, &rows, &rawLen, &next, &dl);
    u32 rawOff = t->caret > lineStart ? t->caret - lineStart : 0;
    if (rawOff > rawLen) rawOff = rawLen;
    u32 visCol = raw_to_vis_col(line, rawLen, rawOff);
    int chunk = wrap_chunk_for_col(visCol, starts, lens, rows);
    u32 xcol = visCol > starts[chunk] ? visCol - starts[chunk] : 0;
    if (xcol > lens[chunk]) xcol = lens[chunk];
    u32 targetStart = lineStart;
    int targetChunk = chunk;
    if (dir < 0) {
        if (chunk > 0) {
            targetChunk = chunk - 1;
        } else {
            u32 prev = pt_prev_line_start(&t->pt, lineStart);
            if (prev == 0xFFFFFFFFu) { set_caret(t, 0, extend); return; }
            targetStart = prev;
            line_wrap_load(t, targetStart, line, disp, starts, lens, &rows, &rawLen, &next, &dl);
            targetChunk = rows - 1;
        }
    } else {
        if (chunk + 1 < rows) {
            targetChunk = chunk + 1;
        } else {
            if (next >= t->pt.total || next <= lineStart) {
                set_caret(t, lineStart + rawLen, extend);
                return;
            }
            targetStart = next;
            line_wrap_load(t, targetStart, line, disp, starts, lens, &rows, &rawLen, &next, &dl);
            targetChunk = 0;
        }
    }
    if (targetChunk < 0) targetChunk = 0;
    if (targetChunk >= rows) targetChunk = rows - 1;
    u32 tx = xcol;
    if (tx > lens[targetChunk]) tx = lens[targetChunk];
    u32 tvis = starts[targetChunk] + tx;
    u32 ro = vis_col_to_raw(line, rawLen, tvis);
    set_caret(t, targetStart + ro, extend);
}
static void home_end_visual(Tab* t, int toEnd, int extend) {
    u32 lineStart = pt_line_start(&t->pt, t->caret);
    static u8 line[LINE_BUF], disp[LINE_BUF];
    static u32 starts[WRAP_CHUNKS], lens[WRAP_CHUNKS];
    int rows = 0; u32 rawLen = 0, next = t->pt.total, dl = 0;
    line_wrap_load(t, lineStart, line, disp, starts, lens, &rows, &rawLen, &next, &dl);
    u32 rawOff = t->caret > lineStart ? t->caret - lineStart : 0;
    if (rawOff > rawLen) rawOff = rawLen;
    u32 visCol = raw_to_vis_col(line, rawLen, rawOff);
    int chunk = wrap_chunk_for_col(visCol, starts, lens, rows);
    u32 tvis = toEnd ? starts[chunk] + lens[chunk] : starts[chunk];
    u32 ro = vis_col_to_raw(line, rawLen, tvis);
    set_caret(t, lineStart + ro, extend);
}

static void move_page(Tab* t, int dir, int extend) {
    int vis = count_visible_lines();
    if (vis < 2) vis = 2;
    for (int i = 0; i < vis; i++) move_line(t, dir, extend);
}
static void move_line(Tab* t, int dir, int extend) {
    if (g_wordWrap) { move_line_visual(t, dir, extend); return; }
    u32 lineStart = pt_line_start(&t->pt, t->caret);
    static u8 curLine[LINE_BUF], tgtLine[LINE_BUF];
    u32 outLen = 0, lb = 0, nx = t->pt.total;
    pt_next_line(&t->pt, lineStart, curLine, LINE_BUF - 8, &outLen, &lb, &nx);
    u32 curRaw = outLen;
    if (curRaw > 0 && curLine[curRaw - 1] == '\r') curRaw--;
    u32 ro = t->caret > lineStart ? t->caret - lineStart : 0;
    if (ro > curRaw) ro = curRaw;
    u32 vcol = raw_to_vis_col(curLine, curRaw, ro);
    u32 targetStart;
    if (dir < 0) {
        u32 prev = pt_prev_line_start(&t->pt, lineStart);
        if (prev == 0xFFFFFFFFu) { set_caret(t, 0, extend); return; }
        targetStart = prev;
    } else {
        u32 nxt = 0;
        pt_line_end(&t->pt, lineStart, &nxt);
        if (nxt >= t->pt.total) {
            u32 end = pt_line_end(&t->pt, lineStart, 0);
            set_caret(t, end, extend); return;
        }
        targetStart = nxt;
    }
    u32 lo = 0, llb = 0, lnx = t->pt.total;
    pt_next_line(&t->pt, targetStart, tgtLine, LINE_BUF - 8, &lo, &llb, &lnx);
    u32 tRaw = lo;
    if (tRaw > 0 && tgtLine[tRaw - 1] == '\r') tRaw--;
    u32 tr = vis_col_to_raw(tgtLine, tRaw, vcol);
    if (tr > tRaw) tr = tRaw;
    set_caret(t, targetStart + tr, extend);
}

static void copy_selection(Tab* t, int cut) {
    u32 a = t->anchor, c = t->caret;
    if (a == c) return;
    if (a > c) { u32 tmp = a; a = c; c = tmp; }
    if (c > t->pt.total) c = t->pt.total;
    u32 len = c - a;
    if (!len) return;
    u8* bytes = (u8*)xalloc(len + 1);
    pt_copy(&t->pt, a, len, bytes);
    int wc = MultiByteToWideChar(CP_UTF8, 0, (const char*)bytes, (int)len, 0, 0);
    wchar_t* wz = (wchar_t*)xalloc((size_t)(wc + 1) * sizeof(wchar_t));
    if (wc > 0) MultiByteToWideChar(CP_UTF8, 0, (const char*)bytes, (int)len, wz, wc);
    wz[wc] = 0;
    wchar_t* cw = (wchar_t*)xalloc((size_t)(wc * 2 + 1) * sizeof(wchar_t));
    int cn = 0;
    for (int i = 0; i < wc; i++) {
        wchar_t ch = wz[i];
        if (ch == L'\r' || ch == L'\n') {
            if (ch == L'\r' && i + 1 < wc && wz[i + 1] == L'\n') i++;
            cw[cn++] = L'\r';
            cw[cn++] = L'\n';
        } else cw[cn++] = ch;
    }
    cw[cn] = 0;
    if (OpenClipboard(g_hwnd)) {
        EmptyClipboard();
        HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, (size_t)(cn + 1) * sizeof(wchar_t));
        if (hg) {
            void* dst = GlobalLock(hg);
            if (dst) { memcpy(dst, cw, (size_t)(cn + 1) * sizeof(wchar_t)); GlobalUnlock(hg); SetClipboardData(CF_UNICODETEXT, hg); }
        }
        CloseClipboard();
    }
    xfree(cw); xfree(wz); xfree(bytes);
    if (cut) {
        tab_edit(t, a, len, 0, 0, 0);
        ensure_caret_visible_and_redraw();
    }
}

static void paste_clipboard(Tab* t) {
    if (!OpenClipboard(g_hwnd)) return;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const wchar_t* ws = (const wchar_t*)GlobalLock(h);
        if (ws) {
            u32 wc = wlen(ws);
            int n = WideCharToMultiByte(CP_UTF8, 0, ws, (int)wc, 0, 0, 0, 0);
            if (n > 0) {
                u8* bytes = (u8*)xalloc(n);
                WideCharToMultiByte(CP_UTF8, 0, ws, (int)wc, (char*)bytes, n, 0, 0);
                u8* norm = (u8*)xalloc((size_t)n * 2 + 1);
                u32 o = 0;
                for (int i = 0; i < n; i++) {
                    u8 c = bytes[i];
                    if (c == '\r' || c == '\n') {
                        if (c == '\r' && i + 1 < n && bytes[i + 1] == '\n') i++;
                        if (t->newline == 2) norm[o++] = '\r';
                        else if (t->newline == 3) norm[o++] = '\n';
                        else { norm[o++] = '\r'; norm[o++] = '\n'; }
                    } else norm[o++] = c;
                }
                if (t->anchor != t->caret) delete_selection(t);
                tab_edit(t, clamp_pos(t, t->caret), 0, norm, o, 0);
                xfree(norm);
                xfree(bytes);
                ensure_caret_visible_and_redraw();
            }
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
}

static int wto_utf8(const wchar_t* s, int n, char* out, int cap) {
    if (n <= 0) return 0;
    int c = WideCharToMultiByte(CP_UTF8, 0, s, n, out, cap, 0, 0);
    return c > 0 ? c : 0;
}
static int bytes_match(const u8* a, const u8* b, u32 n, int matchCase) {
    for (u32 i = 0; i < n; i++) {
        u8 x = a[i], y = b[i];
        if (!matchCase) {
            if (x == 0xC3 && y == 0xC3 && i + 1 < n) {
                u8 x2 = a[i + 1], y2 = b[i + 1];
                if (x2 >= 0x80 && x2 <= 0x9E && x2 != 0x97) x2 += 0x20;
                if (y2 >= 0x80 && y2 <= 0x9E && y2 != 0x97) y2 += 0x20;
                if (x2 != y2) return 0;
                i++;
                continue;
            }
            if (x >= 'A' && x <= 'Z') x += 32;
            if (y >= 'A' && y <= 'Z') y += 32;
        }
        if (x != y) return 0;
    }
    return 1;
}

static void open_find(int mode) {
    if (g_tabCount > 0) {
        Tab* t = &g_tabs[g_active];
        if (t->loaded) {
            u32 a = t->anchor < t->caret ? t->anchor : t->caret;
            u32 c = t->anchor < t->caret ? t->caret : t->anchor;
            if (c > a && c - a <= 255) {
                u8 sb[256];
                pt_copy(&t->pt, a, c - a, sb);
                int wc = MultiByteToWideChar(CP_UTF8, 0, (const char*)sb, (int)(c - a), 0, 0);
                if (wc > 0 && wc <= 255) {
                    wchar_t tmp[256];
                    MultiByteToWideChar(CP_UTF8, 0, (const char*)sb, (int)(c - a), tmp, wc);
                    int ok = 1;
                    for (int i = 0; i < wc; i++) if (tmp[i] == L'\r' || tmp[i] == L'\n') { ok = 0; break; }
                    if (ok) {
                        for (int i = 0; i < wc; i++) g_findText[i] = tmp[i];
                        g_findText[wc] = 0;
                        g_findLen = wc;
                        g_findCursor = wc;
                    }
                }
            }
        }
    }
    g_findMode = mode;
    g_findFocus = 0;
    if (g_findCursor > g_findLen) g_findCursor = g_findLen;
    if (g_replaceCursor > g_replaceLen) g_replaceCursor = g_replaceLen;
    g_findAnchor = g_findCursor;
    g_replaceAnchor = g_replaceCursor;
    compute_layout();
    if (g_tabCount > 0 && g_tabs[g_active].loaded) scroll_to_caret(&g_tabs[g_active]);
    redraw();
}
static void close_find(void) {
    if (g_findMode == 0) return;
    g_findMode = 0;
    g_findFocus = 0;
    g_findHover = -1;
    g_fldUndoCount[0] = g_fldRedoCount[0] = 0;
    g_fldUndoCount[1] = g_fldRedoCount[1] = 0;
    compute_layout();
    redraw();
}
static int wc_is_word(wchar_t c) {
    return c == L'_' || (c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'Z') ||
           (c >= L'a' && c <= L'z') || c >= 128;
}
static wchar_t* fld_str(int w) { return w == 0 ? g_findText : g_replaceText; }
static int* fld_len(int w) { return w == 0 ? &g_findLen : &g_replaceLen; }
static int* fld_cur(int w) { return w == 0 ? &g_findCursor : &g_replaceCursor; }
static int* fld_anc(int w) { return w == 0 ? &g_findAnchor : &g_replaceAnchor; }
static void fld_clamp(int w) {
    int* len = fld_len(w); int* cur = fld_cur(w); int* anc = fld_anc(w);
    if (*len < 0) *len = 0;
    if (*len > 255) *len = 255;
    if (*cur < 0) *cur = 0; if (*cur > *len) *cur = *len;
    if (*anc < 0) *anc = 0; if (*anc > *len) *anc = *len;
}
static void fld_snap(int w, FieldSnap* s) {
    int len = *fld_len(w);
    memcpy(s->text, fld_str(w), (size_t)(len + 1) * sizeof(wchar_t));
    s->len = len; s->cur = *fld_cur(w); s->anc = *fld_anc(w);
}
static void fld_restore(int w, const FieldSnap* s) {
    memcpy(fld_str(w), s->text, (size_t)(s->len + 1) * sizeof(wchar_t));
    *fld_len(w) = s->len; *fld_cur(w) = s->cur; *fld_anc(w) = s->anc;
}
static void fld_push_undo(int w) {
    int c = g_fldUndoCount[w];
    if (c >= FIELD_UNDO_CAP) {
        for (int i = 1; i < FIELD_UNDO_CAP; i++) g_fldUndo[w][i - 1] = g_fldUndo[w][i];
        c = FIELD_UNDO_CAP - 1;
    }
    fld_snap(w, &g_fldUndo[w][c]);
    g_fldUndoCount[w] = c + 1;
    g_fldRedoCount[w] = 0;
}
static void fld_undo(int w) {
    if (g_fldUndoCount[w] <= 0) return;
    int rc = g_fldRedoCount[w];
    if (rc >= FIELD_UNDO_CAP) {
        for (int i = 1; i < FIELD_UNDO_CAP; i++) g_fldRedo[w][i - 1] = g_fldRedo[w][i];
        rc = FIELD_UNDO_CAP - 1;
    }
    fld_snap(w, &g_fldRedo[w][rc]);
    g_fldRedoCount[w] = rc + 1;
    FieldSnap s = g_fldUndo[w][--g_fldUndoCount[w]];
    fld_restore(w, &s);
    fld_clamp(w);
}
static void fld_redo(int w) {
    if (g_fldRedoCount[w] <= 0) return;
    int uc = g_fldUndoCount[w];
    if (uc >= FIELD_UNDO_CAP) {
        for (int i = 1; i < FIELD_UNDO_CAP; i++) g_fldUndo[w][i - 1] = g_fldUndo[w][i];
        uc = FIELD_UNDO_CAP - 1;
    }
    fld_snap(w, &g_fldUndo[w][uc]);
    g_fldUndoCount[w] = uc + 1;
    FieldSnap s = g_fldRedo[w][--g_fldRedoCount[w]];
    fld_restore(w, &s);
    fld_clamp(w);
}
static void fld_delete_sel(int w) {
    fld_clamp(w);
    wchar_t* field = fld_str(w); int* len = fld_len(w); int* cur = fld_cur(w); int* anc = fld_anc(w);
    int a = *anc < *cur ? *anc : *cur;
    int b = *anc < *cur ? *cur : *anc;
    if (a == b) return;
    memmove_(&field[a], &field[b], (size_t)(*len - b + 1) * sizeof(wchar_t));
    *len -= b - a;
    *cur = a; *anc = a;
    field[*len] = 0;
}
static void fld_copy_sel(int w) {
    fld_clamp(w);
    wchar_t* field = fld_str(w); int* cur = fld_cur(w); int* anc = fld_anc(w);
    int a = *anc < *cur ? *anc : *cur;
    int b = *anc < *cur ? *cur : *anc;
    if (a == b) return;
    int n = b - a;
    if (!OpenClipboard(g_hwnd)) return;
    EmptyClipboard();
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, (size_t)(n + 1) * sizeof(wchar_t));
    if (hg) {
        void* dst = GlobalLock(hg);
        if (dst) {
            memcpy(dst, field + a, (size_t)n * sizeof(wchar_t));
            ((wchar_t*)dst)[n] = 0;
            GlobalUnlock(hg);
            SetClipboardData(CF_UNICODETEXT, hg);
        }
    }
    CloseClipboard();
}

static void set_field_cursor_from_x(int which, int mx) {
    FindLayout fl;
    find_layout(&fl);
    int* r = which == 0 ? fl.in1 : fl.in2;
    wchar_t* txt = which == 0 ? g_findText : g_replaceText;
    int len = which == 0 ? g_findLen : g_replaceLen;
    int* cur = which == 0 ? &g_findCursor : &g_replaceCursor;
    int* anc = which == 0 ? &g_findAnchor : &g_replaceAnchor;
    int tx = r[0] + S(7);
    int best = 0;
    for (int i = 1; i <= len; i++) {
        int w = text_width_w(gfx.ui12, txt, i);
        if (tx + w - S(3) <= mx) best = i;
        else break;
    }
    *cur = best;
    *anc = best;
}

static void paste_find_field(void) {
    if (g_findMode == 0 || g_findFocus < 0) return;
    if (!OpenClipboard(g_hwnd)) return;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const wchar_t* ws = (const wchar_t*)GlobalLock(h);
        if (ws) {
            int w = g_findFocus;
            fld_push_undo(w);
            fld_delete_sel(w);
            wchar_t* field = fld_str(w);
            int* len = fld_len(w);
            int* cur = fld_cur(w);
            int* anc = fld_anc(w);
            for (const wchar_t* p = ws; *p && *len < 255; p++) {
                if (*p == L'\r' || *p == L'\n') continue;
                memmove_(&field[*cur + 1], &field[*cur], (size_t)(*len - *cur + 1) * sizeof(wchar_t));
                field[*cur] = *p;
                (*cur)++;
                (*len)++;
            }
            field[*len] = 0;
            *anc = *cur;
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    redraw();
}
static void find_step(int dir) {
    if (g_findLen <= 0 || g_tabCount <= 0) return;
    Tab* t = &g_tabs[g_active];
    if (!t->loaded) return;
    char needle[1024];
    int nlen = wto_utf8(g_findText, g_findLen, needle, sizeof(needle));
    if (nlen <= 0) return;
    u32 total = t->pt.total;
    if (total == 0) return;
    u8* buf = (u8*)xalloc(total);
    pt_copy(&t->pt, 0, total, buf);
    u32 sa = t->anchor < t->caret ? t->anchor : t->caret;
    u32 sc = t->anchor < t->caret ? t->caret : t->anchor;
    if (sa > total) sa = total;
    if (sc > total) sc = total;
    u32 found = 0xFFFFFFFFu;
    if (dir >= 0) {
        u32 start = sc;
        for (u32 i = start; i + (u32)nlen <= total; i++) {
            if (bytes_match(buf + i, (const u8*)needle, (u32)nlen, g_findMatchCase)) { found = i; break; }
        }
        if (found == 0xFFFFFFFFu) {
            u32 lim = start + (u32)nlen <= total ? start : total;
            for (u32 i = 0; i <= start && i + (u32)nlen <= total && i < lim + 1; i++) {
                if (bytes_match(buf + i, (const u8*)needle, (u32)nlen, g_findMatchCase)) { found = i; break; }
            }
        }
    } else {
        if (sa >= (u32)nlen) {
            for (u32 i = sa - (u32)nlen + 1; i > 0; i--) {
                u32 j = i - 1;
                if (j + (u32)nlen <= total && bytes_match(buf + j, (const u8*)needle, (u32)nlen, g_findMatchCase)) { found = j; break; }
            }
        }
        if (found == 0xFFFFFFFFu && total >= (u32)nlen) {
            for (u32 j = total - (u32)nlen + 1; j > 0; j--) {
                u32 i = j - 1;
                if (bytes_match(buf + i, (const u8*)needle, (u32)nlen, g_findMatchCase)) { found = i; break; }
            }
        }
    }
    xfree(buf);
    if (found == 0xFFFFFFFFu) return;
    t->anchor = found;
    t->caret = found + (u32)nlen;
    ensure_caret_visible_and_redraw();
}

static void replace_selected_if_match(void) {
    if (g_findLen <= 0 || g_tabCount <= 0) return;
    Tab* t = &g_tabs[g_active];
    if (!t->loaded) return;
    char needle[1024];
    int nlen = wto_utf8(g_findText, g_findLen, needle, sizeof(needle));
    if (nlen <= 0) return;
    u32 total = t->pt.total;
    u32 a = t->anchor < t->caret ? t->anchor : t->caret;
    u32 c = t->anchor < t->caret ? t->caret : t->anchor;
    if (a > total) a = total;
    if (c > total) c = total;
    if (c - a != (u32)nlen) return;
    u8* sel = (u8*)xalloc(nlen);
    pt_copy(&t->pt, a, (u32)nlen, sel);
    int ok = bytes_match(sel, (const u8*)needle, (u32)nlen, g_findMatchCase);
    xfree(sel);
    if (!ok) return;
    char repl[1024];
    int rlen = wto_utf8(g_replaceText, g_replaceLen, repl, sizeof(repl));
    tab_edit(t, a, (u32)nlen, (const u8*)repl, (u32)rlen, 0);
    t->anchor = a; t->caret = a + (u32)rlen;
    update_window_title();
}

static void replace_one_action(void) {
    if (g_findMode == 0 || g_findLen <= 0) return;
    replace_selected_if_match();
    find_step(1);
    redraw();
}

static void replace_all_action(void) {
    if (g_findLen <= 0 || g_tabCount <= 0) return;
    Tab* t = &g_tabs[g_active];
    if (!t->loaded) return;
    char needle[1024], repl[1024];
    int nlen = wto_utf8(g_findText, g_findLen, needle, sizeof(needle));
    int rlen = wto_utf8(g_replaceText, g_replaceLen, repl, sizeof(repl));
    if (nlen <= 0) return;
    u32 total = t->pt.total;
    if (total == 0) return;
    u8* buf = (u8*)xalloc(total);
    pt_copy(&t->pt, 0, total, buf);
    u32 maxOut = total + (total / (u32)nlen + 1) * (u32)(rlen > nlen ? rlen - nlen : 0) + (u32)(rlen > 0 ? rlen : 0);
    u8* out = (u8*)xalloc(maxOut);
    u32 olen = 0, pos = 0, count = 0;
    while (pos <= total) {
        u32 idx = 0xFFFFFFFFu;
        for (u32 i = pos; i + (u32)nlen <= total; i++) {
            if (bytes_match(buf + i, (const u8*)needle, (u32)nlen, g_findMatchCase)) { idx = i; break; }
        }
        if (idx == 0xFFFFFFFFu) break;
        u32 keep = idx - pos;
        memcpy(out + olen, buf + pos, keep); olen += keep;
        memcpy(out + olen, repl, (u32)rlen); olen += (u32)rlen;
        pos = idx + (u32)nlen;
        count++;
    }
    if (count > 0) {
        u32 keep = total - pos;
        if (keep) { memcpy(out + olen, buf + pos, keep); olen += keep; }
        tab_edit(t, 0, total, out, olen, 0);
        t->anchor = 0; t->caret = 0;
        update_window_title();
        ensure_caret_visible_and_redraw();
    }
    xfree(out); xfree(buf);
}

static void find_enter_key(void) {
    if (g_findMode == 2 && g_findFocus == 1) replace_one_action();
    else find_step(1);
}

static void wheel_scroll(int deltaLines) {
    Tab* t = &g_tabs[g_active];
    if (!t->loaded) return;
    if (g_wordWrap) {
        if (deltaLines > 0) {
            for (int i = 0; i < deltaLines; i++) {
                if (t->topWrapRow > 0) { t->topWrapRow--; continue; }
                u32 prev = pt_prev_line_start(&t->pt, t->topOffset);
                if (prev == 0xFFFFFFFFu) break;
                t->topOffset = prev;
                u32 rows = line_wrap_rows_at(t, prev, 0);
                t->topWrapRow = rows > 1 ? rows - 1 : 0;
            }
        } else {
            for (int i = 0; i < -deltaLines; i++) {
                u32 next = 0;
                u32 rows = line_wrap_rows_at(t, t->topOffset, &next);
                if (rows == 0) rows = 1;
                if (t->topWrapRow + 1 < rows) { t->topWrapRow++; continue; }
                if (next <= t->topOffset || next >= t->pt.total) break;
                t->topOffset = next;
                t->topWrapRow = 0;
            }
        }
        redraw();
        return;
    }
    if (deltaLines > 0) {
        for (int i = 0; i < deltaLines; i++) {
            u32 prev = pt_prev_line_start(&t->pt, t->topOffset);
            if (prev == 0xFFFFFFFFu) break;
            t->topOffset = prev;
        }
    } else {
        for (int i = 0; i < -deltaLines; i++) {
            u8 tmp[1]; u32 next = t->topOffset;
            pt_next_line(&t->pt, t->topOffset, tmp, 0, 0, 0, &next);
            if (next <= t->topOffset || next > t->pt.total) break;
            t->topOffset = next;
        }
    }
    redraw();
}

static int hit_tab(int mx, int my, int* outClose) {
    *outClose = 0;
    int vpL = tab_viewport_l(), vpR = tab_viewport_r();
    if (my < S10(96) || my > S10(416)) return -1;
    if (mx < vpL || mx >= vpR) return -1;
    if (tab_overflow()) {
        if (mx < vpL + tab_cover_w() || mx >= vpR - tab_cover_w()) return -1;
    }
    int tabW = g_tabW;
    for (int i = 0; i < g_tabCount; i++) {
        int cx = tab_cell_x(i);
        if (mx >= cx && mx < cx + tabW) {
            if (i == g_active && mx > cx + tabW - S(20)) *outClose = 1;
            return i;
        }
    }
    return -1;
}

static u32 editor_pos_from_mouse(int mx, int my) {
    Tab* t = &g_tabs[g_active];
    if (!t->loaded) return 0;
    int padL = g_ox + S10(168);
    int startY = g_editorTop + S(16) - 1;
    int row = (my - startY) / g_lineH;
    if (row < 0) row = 0;
    u32 lineStart = t->topOffset;
    static u8 line[LINE_BUF];
    if (!g_wordWrap) {
        u8 tmp[1]; u32 next = lineStart;
        for (int i = 0; i < row; i++) {
            pt_next_line(&t->pt, lineStart, tmp, 0, 0, 0, &next);
            if (next <= lineStart) break;
            lineStart = next;
            if (lineStart >= t->pt.total) break;
        }
        u32 outLen = 0, lineBytes = 0;
        pt_next_line(&t->pt, lineStart, line, LINE_BUF - 8, &outLen, &lineBytes, &next);
        u32 rawLen = outLen;
        if (rawLen > 0 && line[rawLen - 1] == '\r') rawLen--;
        int col = (mx - padL) / g_cw + (int)t->hOffsetCol;
        if (col < 0) col = 0;
        u32 ro = vis_col_to_raw(line, rawLen, (u32)col);
        u32 pos = lineStart + ro;
        if (pos > lineStart + rawLen) pos = lineStart + rawLen;
        return pos;
    }
    int mc = wrap_max_cols();
    int guard = 0;
    while (guard++ < 100000) {
        u32 outLen = 0, lineBytes = 0, next = t->pt.total;
        pt_next_line(&t->pt, lineStart, line, LINE_BUF - 8, &outLen, &lineBytes, &next);
        u32 rawLen = outLen;
        if (rawLen > 0 && line[rawLen - 1] == '\r') rawLen--;
        static u8 disp[LINE_BUF];
        u32 dl = expand_line_disp(line, rawLen, disp, sizeof(disp));
        static u32 starts[WRAP_CHUNKS], lens[WRAP_CHUNKS];
        int rows = wrap_chunks_disp(disp, dl, starts, lens, WRAP_CHUNKS);
        (void)mc;
        int firstRow = (lineStart == t->topOffset) ? (int)t->topWrapRow : 0;
        if (firstRow >= rows) firstRow = rows - 1;
        if (firstRow < 0) firstRow = 0;
        int avail = rows - firstRow;
        if (row < avail) {
            int r = firstRow + row;
            int xcol = (mx - padL) / g_cw;
            if (xcol < 0) xcol = 0;
            if ((u32)xcol > lens[r]) xcol = (int)lens[r];
            u32 visCol = starts[r] + (u32)xcol;
            u32 ro = vis_col_to_raw(line, rawLen, visCol);
            u32 pos = lineStart + ro;
            if (pos > lineStart + rawLen) pos = lineStart + rawLen;
            return pos;
        }
        row -= avail;
        if (next >= t->pt.total || next <= lineStart) break;
        lineStart = next;
    }
    return t->pt.total;
}

static void click_editor(int mx, int my, int extend) {
    Tab* t = &g_tabs[g_active];
    if (!t->loaded) return;
    u32 pos = editor_pos_from_mouse(mx, my);
    t->caret = pos;
    if (!extend) t->anchor = pos;
    ensure_caret_visible_and_redraw();
}

static void select_word_at_mouse(int mx, int my) {
    Tab* t = &g_tabs[g_active];
    if (!t->loaded) return;
    u32 pos = editor_pos_from_mouse(mx, my);
    u32 len = t->pt.total;
    u8 b = 0;
    if (pos < len) pt_copy(&t->pt, pos, 1, &b);
    int isw = (b=='_' || (b>='0'&&b<='9') || (b>='A'&&b<='Z') || (b>='a'&&b<='z') || b>=0x80);
    u32 a = pos, c = pos;
    if (isw) {
        while (a > 0) {
            u8 q = 0; pt_copy(&t->pt, a - 1, 1, &q);
            int qw = (q=='_' || (q>='0'&&q<='9') || (q>='A'&&q<='Z') || (q>='a'&&q<='z') || q>=0x80);
            if (!qw) break;
            a--;
        }
        while (c < len) {
            u8 q = 0; pt_copy(&t->pt, c, 1, &q);
            int qw = (q=='_' || (q>='0'&&q<='9') || (q>='A'&&q<='Z') || (q>='a'&&q<='z') || q>=0x80);
            if (!qw) break;
            c++;
        }
    }
    t->anchor = a; t->caret = c;
    redraw();
}

static void wrap_selection_markers(Tab* t, const char* mark) {
    t->formatted = 1;
    u32 m = slen(mark);
    u32 a = t->anchor < t->caret ? t->anchor : t->caret;
    u32 c = t->anchor < t->caret ? t->caret : t->anchor;
    if (a > t->pt.total) a = t->pt.total;
    if (c > t->pt.total) c = t->pt.total;
    if (a == c) {
        u8 buf[16];
        memcpy(buf, mark, m); memcpy(buf + m, mark, m);
        tab_edit(t, a, 0, buf, 2 * m, 0);
        t->anchor = a + m; t->caret = a + m;
    } else {
        u32 len = c - a;
        u8* out = (u8*)xalloc(2 * m + len);
        memcpy(out, mark, m);
        pt_copy(&t->pt, a, len, out + m);
        memcpy(out + m + len, mark, m);
        tab_edit(t, a, len, out, 2 * m + len, 0);
        xfree(out);
        t->anchor = a + m; t->caret = a + m + len;
    }
    ensure_caret_visible_and_redraw();
}

static void apply_line_prefix(Tab* t, const char* prefix, int normal) {
    t->formatted = 1;
    u32 pos = t->caret > t->pt.total ? t->pt.total : t->caret;
    u32 ls = pt_line_start(&t->pt, pos);
    u8 head[4] = {0,0,0,0};
    u32 hlen = t->pt.total - ls; if (hlen > 4) hlen = 4;
    if (hlen) pt_copy(&t->pt, ls, hlen, head);
    int oldLen = 0;
    if (hlen >= 4 && head[0]=='#' && head[1]=='#' && head[2]=='#' && head[3]==' ') oldLen = 4;
    else if (hlen >= 3 && head[0]=='#' && head[1]=='#' && head[2]==' ') oldLen = 3;
    else if (hlen >= 2 && head[0]=='#' && head[1]==' ') oldLen = 2;
    else if (hlen >= 3 && head[0]=='1' && head[1]=='.' && head[2]==' ') oldLen = 3;
    else if (hlen >= 2 && head[0]=='-' && head[1]==' ') oldLen = 2;
    if (oldLen) tab_edit(t, ls, (u32)oldLen, 0, 0, 0);
    if (!normal && prefix && prefix[0]) {
        tab_edit(t, ls, 0, (const u8*)prefix, slen(prefix), 0);
    }
    ensure_caret_visible_and_redraw();
}

static void reload_tab(Tab* t) {
    if (!t->path[0]) return;
    if (t->dirty) {
        int r = ask_save_changes_panel(t->title);
        if (r == IDCANCEL) return;
        if (r == IDYES && !tab_save(t, 0)) return;
    }
    wchar_t path[PATH_CAP];
    wcopy(path, t->path, PATH_CAP);
    u32 caret = t->caret, anchor = t->anchor;
    tab_free(t);
    wcopy(t->path, path, PATH_CAP);
    set_title_basename(t);
    t->enc = 5; t->newline = 1;
    load_tab_file(t);
    if (caret > t->pt.total) caret = t->pt.total;
    if (anchor > t->pt.total) anchor = t->pt.total;
    t->caret = caret; t->anchor = anchor;
    t->topOffset = 0; t->topWrapRow = 0; t->hOffsetCol = 0;
    scroll_to_caret(t);
    update_window_title();
    schedule_session_save();
    redraw();
}

static void menu_execute(int act) {
    if (g_tabCount <= 0) return;
    Tab* t = &g_tabs[g_active];
    switch (act) {
    case A_NEW: new_tab(); break;
    case A_OPEN: open_file_dialog(); break;
    case A_RELOAD: reload_tab(t); break;
    case A_SAVE: if (tab_save(t, 0)) { update_window_title(); redraw(); } break;
    case A_SAVEAS: if (tab_save(t, 1)) { update_window_title(); redraw(); } break;
    case A_PRINT: print_tab(t); break;
    case A_CLOSE: close_tab(g_active); break;
    case A_CLOSE_OTHERS:
        while (g_tabCount > 1) {
            int idx = (g_active == 0) ? 1 : 0;
            int before = g_tabCount;
            close_tab(idx);
            if (g_tabCount == before) break;
        }
        break;
    case A_CLOSE_ALL:
        while (g_tabCount > 1) {
            int before = g_tabCount;
            close_tab(g_tabCount - 1);
            if (g_tabCount == before) break;
        }
        if (g_tabCount == 1) {
            Tab* bt = &g_tabs[0];
            if (bt->path[0] || bt->dirty || bt->pt.total) close_tab(0);
        }
        break;
    case A_EXIT: PostMessageW(g_hwnd, WM_CLOSE, 0, 0); break;
    case A_UNDO: tab_undo(t); ensure_caret_visible_and_redraw(); break;
    case A_REDO: tab_redo(t); ensure_caret_visible_and_redraw(); break;
    case A_CUT: copy_selection(t, 1); break;
    case A_COPY: copy_selection(t, 0); break;
    case A_PASTE: paste_clipboard(t); break;
    case A_SELALL: t->anchor = 0; t->caret = t->pt.total; ensure_caret_visible_and_redraw(); break;
    case A_FIND: open_find(1); break;
    case A_REPLACE: open_find(2); break;
    case A_TIME: insert_datetime(t); break;
    case A_WORDWRAP: g_wordWrap = !g_wordWrap; t->topWrapRow = 0; t->hOffsetCol = 0; scroll_to_caret(t); schedule_session_save(); redraw(); break;
    case A_STATUSBAR: g_showStatus = !g_showStatus; compute_layout(); scroll_to_caret(t); schedule_session_save(); redraw(); break;
    case A_ZOOM_IN: set_zoom(g_zoom + 10); break;
    case A_ZOOM_OUT: set_zoom(g_zoom - 10); break;
    case A_ZOOM_RESET: set_zoom(100); break;
    case A_H1: apply_line_prefix(t, "# ", 0); break;
    case A_H2: apply_line_prefix(t, "## ", 0); break;
    case A_H3: apply_line_prefix(t, "### ", 0); break;
    case A_H0: apply_line_prefix(t, 0, 1); break;
    case A_BULLET: apply_line_prefix(t, "- ", 0); break;
    case A_NUM: apply_line_prefix(t, "1. ", 0); break;
    }
}

static void drag_select_step(int mx, int my) {
    if (g_tabCount <= 0) return;
    Tab* t = &g_tabs[g_active];
    if (!t->loaded) return;
    int padL = g_ox + S10(168);
    int startY = g_editorTop + S(16) - 1;
    int yLimit = startY + count_visible_lines() * g_lineH;
    int rightClip = g_ox + g_contentW - S(14);
    if (my < startY) {
        wheel_scroll(1);
        my = startY;
    } else if (my >= yLimit) {
        wheel_scroll(-1);
        my = yLimit - 1;
    }
    if (!g_wordWrap) {
        if (mx < padL) {
            if (t->hOffsetCol > 0) t->hOffsetCol--;
            mx = padL;
        } else if (mx >= rightClip) {
            if (t->hOffsetCol < g_hsTotalCols) t->hOffsetCol++;
            mx = rightClip - 1;
        }
    }
    t->caret = editor_pos_from_mouse(mx, my);
    scroll_to_caret(t);
    redraw();
}

static int menu_bar_hit(int mx, int my) {
    if (my < g_menuY || my > g_menuY + g_menuH) return -1;
    int cx = mx - g_ox;
    if (cx >= S10(40) && cx < S10(728)) return M_FILE;
    if (cx >= S10(808) && cx < S10(1368)) return M_EDIT;
    if (cx >= S10(1448) && cx < S10(1848)) return M_VIEW;
    if (cx >= S10(2184) && cx < S10(2752)) return M_H1;
    if (cx >= S10(2752) && cx < S10(3320)) return M_LIST;
    if (cx >= S10(3960) && cx < S10(4280)) return M_MORE;
    return -1;
}

static int menu_popup_hit(int mx, int my) {
    if (!g_menuOpen) return -1;
    int x, y, w, h;
    menu_popup_rect(g_menuOpen, &x, &y, &w, &h);
    int pad = S(4), rowH = S(30);
    int count = 0;
    menu_items(g_menuOpen, &count);
    if (mx < x || mx >= x + w || my < y || my >= y + h) return -1;
    int idx = (my - y - pad) / rowH;
    if (idx < 0 || idx >= count) return -1;
    return idx;
}

static void load_active_after_show(void) {
    /* apply dark titlebar dynamically after ShowWindow (keeps launch link minimal) */
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (dwm) {
        typedef HRESULT (WINAPI *PDwmSetWindowAttribute)(HWND, DWORD, LPCVOID, DWORD);
        PDwmSetWindowAttribute fn = (PDwmSetWindowAttribute)(void*)GetProcAddress(dwm, "DwmSetWindowAttribute");
        if (fn) {
            BOOL en = TRUE;
            fn(g_hwnd, 20, &en, sizeof(en));
            fn(g_hwnd, 19, &en, sizeof(en));
            DWORD corner = 3; /* DWMWCP_ROUNDSMALL */
            fn(g_hwnd, 33, &corner, sizeof(corner));
            COLORREF borderCol = RGB(0x3D, 0x3D, 0x3D);
            fn(g_hwnd, 34, &borderCol, sizeof(borderCol));
        }
    }
    /* background is rendered dark anyway */
    if (g_tabCount > 0) {
        Tab* t = &g_tabs[g_active];
        if (!t->loaded) {
            load_tab_file(t);
            t->topOffset = 0;
            t->topWrapRow = 0;
            t->hOffsetCol = 0;
            if (t->caret > t->pt.total) t->caret = t->pt.total;
            if (t->anchor > t->pt.total) t->anchor = t->pt.total;
            update_window_title();
        }
        if (t->loaded) {
            scroll_to_caret(t);
            redraw();
        }
    }
    SetTimer(g_hwnd, 1, 120, 0);
}

static void apply_dpi_change(HWND hwnd, int nd, const RECT* pr) {
    if (nd < 48 || nd > 960) nd = GetDpiForWindow(hwnd);
    g_dpi = nd;
    gfx_cleanup();
    gfx_init();
    if (g_zoom != 100) rebuild_editor_font();
    if (pr) {
        SetWindowPos(hwnd, 0, pr->left, pr->top, pr->right - pr->left, pr->bottom - pr->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
    compute_layout();
    gfx_resize(g_width, g_height);
    ensure_tab_visible();
    if (g_tabCount > 0 && g_tabs[g_active].loaded) scroll_to_caret(&g_tabs[g_active]);
    redraw();
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_dlgActive && msg != WM_PAINT) {
        switch (msg) {
        case WM_MOUSEMOVE: {
            int mx = (short)(lp & 0xFFFF), my = (short)((lp >> 16) & 0xFFFF);
            int hov = dialog_hit_button(mx, my);
            if (hov != g_dlgHover) { g_dlgHover = hov; redraw(); }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            int mx = (short)(lp & 0xFFFF);
            int my = (short)((lp >> 16) & 0xFFFF);
            int b = dialog_hit_button(mx, my);
            if (b == 0) { g_dlgResult = IDYES; PostMessageW(hwnd, WM_NULL, 0, 0); }
            else if (b == 1) { g_dlgResult = IDNO; PostMessageW(hwnd, WM_NULL, 0, 0); }
            else if (b == 2) { g_dlgResult = IDCANCEL; PostMessageW(hwnd, WM_NULL, 0, 0); }
            return 0;
        }
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDOWN:
        case WM_MOUSEWHEEL:
            return 0;
        case WM_KEYDOWN: {
            int shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
            if (wp == VK_TAB) {
                g_dlgFocus = (g_dlgFocus + (shift ? 2 : 1)) % 3;
                g_dlgHover = -1;
                redraw();
            } else if (wp == VK_RIGHT || wp == VK_DOWN) {
                g_dlgFocus = (g_dlgFocus + 1) % 3;
                g_dlgHover = -1;
                redraw();
            } else if (wp == VK_LEFT || wp == VK_UP) {
                g_dlgFocus = (g_dlgFocus + 2) % 3;
                g_dlgHover = -1;
                redraw();
            } else if (wp == VK_RETURN || wp == VK_SPACE) {
                g_dlgResult = (g_dlgFocus == 0) ? IDYES : (g_dlgFocus == 1 ? IDNO : IDCANCEL);
                PostMessageW(hwnd, WM_NULL, 0, 0);
            } else if (wp == VK_ESCAPE) {
                g_dlgResult = IDCANCEL;
                PostMessageW(hwnd, WM_NULL, 0, 0);
            }
            return 0;
        }
        case WM_CHAR:
            return 0;
        case WM_CLOSE:
            g_dlgResult = IDCANCEL; PostMessageW(hwnd, WM_NULL, 0, 0);
            return 0;
        }
    }
    switch (msg) {
    case WM_DROPFILES: {
        HDROP hd = (HDROP)wp;
        if (pDragQueryFileW && pDragFinish) {
            UINT n = pDragQueryFileW(hd, 0xFFFFFFFFu, 0, 0);
            wchar_t dp[PATH_CAP];
            for (UINT i = 0; i < n; i++) {
                UINT dl = pDragQueryFileW(hd, i, dp, PATH_CAP);
                if (!dl || dl >= PATH_CAP) continue;
                DWORD at = GetFileAttributesW(dp);
                if (at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_DIRECTORY)) continue;
                open_path_in_tab(dp);
            }
            pDragFinish(hd);
        }
        return 0;
    }
    case WM_CREATE:
        g_hwnd = hwnd;
        g_dpi = GetDpiForWindow(hwnd);
        ensure_shell32();
        if (pDragAcceptFiles) pDragAcceptFiles(hwnd, TRUE);
        gfx_init();
        if (g_zoom != 100) rebuild_editor_font();
        {
            UINT bt = GetCaretBlinkTime();
            if (bt == 0 || bt == 0xFFFFFFFFu) bt = 530;
            SetTimer(hwnd, 2, bt, 0);
        }
        {
            HICON ic = (HICON)LoadImageW(g_inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR);
            HICON ics = (HICON)LoadImageW(g_inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
            if (ic) SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)ic);
            if (ics) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)ics);
        }
        compute_layout();
        ensure_tab_visible();
        PostMessageW(hwnd, WM_APP + 1, 0, 0);
        return 0;
    case WM_NCCALCSIZE:
        if (wp) return 0;
        break;
    case WM_GETMINMAXINFO: {
        MINMAXINFO* mmi = (MINMAXINFO*)lp;
        mmi->ptMinTrackSize.x = S10(3430);
        mmi->ptMinTrackSize.y = S10(2880);
        HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi;
        memset(&mi, 0, sizeof(mi));
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(mon, &mi)) {
            mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
            mmi->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
            mmi->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
            mmi->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
        }
        return 0;
    }
    case WM_NCHITTEST: {
        POINT p; p.x = (short)(lp & 0xFFFF); p.y = (short)((lp >> 16) & 0xFFFF);
        ScreenToClient(hwnd, &p);
        if (!IsZoomed(hwnd)) {
            int M = g_margin ? g_margin : S10(64);
            if (p.y >= g_height - M && p.x < M) return HTBOTTOMLEFT;
            if (p.y >= g_height - M && p.x >= g_width - M) return HTBOTTOMRIGHT;
            if (p.x < M) return HTLEFT;
            if (p.x >= g_width - M) return HTRIGHT;
            if (p.y >= g_height - M) return HTBOTTOM;
            if (p.y < 2) return HTTOP;
        }
        int ccx = p.x - g_ox;
        if (p.y >= 0 && p.y <= g_titleH) {
            int inPane = ccx >= S10(400) && ccx < S10(4472);
            int inCap = ccx >= S10(4844) && ccx < S10(4844) + 3 * S10(464);
            if (!inPane && !inCap) return HTCAPTION;
        }
        return HTCLIENT;
    }
    case WM_APP + 1:
        load_active_after_show();
        return 0;
    case WM_DPICHANGED: {
        apply_dpi_change(hwnd, (int)(wp >> 16), (const RECT*)lp);
        return 0;
    }
    case WM_TIMER:
        if (wp == 1) {
            KillTimer(hwnd, 1);
            SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
        } else if (wp == 2) {
            g_caretOn = !g_caretOn;
            if (gfx.bits && !g_dlgActive) InvalidateRect(hwnd, 0, FALSE);
        } else if (wp == 3) {
            KillTimer(hwnd, 3);
            if (g_needSessionSave) save_session();
        } else if (wp == 4) {
            if (g_dragging) {
                int mx = g_dragX, my = g_dragY;
                int startY = g_editorTop + S(16) - 1;
                int yLimit = startY + count_visible_lines() * g_lineH;
                int padL = g_ox + S10(168);
                int rightClip = g_ox + g_contentW - S(14);
                int edge = (my < startY || my >= yLimit) ||
                           (!g_wordWrap && (mx < padL || mx >= rightClip));
                if (edge) drag_select_step(mx, my);
            }
        }
        return 0;
    case WM_SIZE:
        compute_layout();
        gfx_resize(g_width, g_height);
        ensure_tab_visible();
        schedule_session_save();
        redraw();
        return 0;
    case WM_EXITSIZEMOVE:
        schedule_session_save();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (gfx.bits) render_frame();
        if (gfx.bits) BitBlt(dc, 0, 0, g_width, g_height, gfx.memDC, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SETFOCUS:
        g_focused = 1;
        redraw();
        return 0;
    case WM_KILLFOCUS:
        g_focused = 0;
        redraw();
        return 0;
    case WM_LBUTTONDOWN: {
        int mx = (short)(lp & 0xFFFF), my = (short)((lp >> 16) & 0xFFFF);
        SetFocus(hwnd);
        int ccx = mx - g_ox;
        if (g_menuOpen) {
            int idx = menu_popup_hit(mx, my);
            if (idx >= 0) {
                int count = 0;
                const MenuItemDef* items = menu_items(g_menuOpen, &count);
                int act = (idx < count) ? items[idx].act : 0;
                g_menuOpen = 0; g_menuHover = -1;
                if (act) menu_execute(act);
                redraw();
                return 0;
            }
            int mid = menu_bar_hit(mx, my);
            if (mid >= 0) {
                g_menuOpen = (mid == g_menuOpen) ? 0 : mid;
                g_menuHover = -1; redraw(); return 0;
            }
            g_menuOpen = 0; g_menuHover = -1; redraw();
            return 0;
        }
        if (g_findMode) {
            FindLayout fl; find_layout(&fl);
            if (my >= fl.barY && my < fl.barY + fl.barH) {
                int hit = find_hit_control(mx, my);
                if (hit == 100) {
                    g_findFocus = 0; set_field_cursor_from_x(0, mx);
                    g_fieldDragging = 1; g_fieldDragWhich = 0; SetCapture(hwnd);
                    redraw();
                }
                else if (hit == 101) {
                    g_findFocus = 1; set_field_cursor_from_x(1, mx);
                    g_fieldDragging = 1; g_fieldDragWhich = 1; SetCapture(hwnd);
                    redraw();
                }
                else if (hit == 102) { g_findMatchCase = !g_findMatchCase; redraw(); }
                else if (hit == 103) { close_find(); }
                else if (hit >= 0 && hit < fl.btnCount) {
                    int id = fl.btnIds[hit];
                    if (id == FB_FINDNEXT) find_step(1);
                    else if (id == FB_FINDPREV) find_step(-1);
                    else if (id == FB_REPLACE) replace_one_action();
                    else if (id == FB_REPLACEALL) replace_all_action();
                    redraw();
                }
                return 0;
            }
        }
        if (my >= 0 && my <= S10(320)) {
            int bw = S10(464);
            int minX = S10(4844), maxX = S10(5308), closeX = S10(5780);
            if (ccx >= minX && ccx < minX + bw) { ShowWindow(hwnd, SW_MINIMIZE); return 0; }
            if (ccx >= maxX && ccx < maxX + bw) { ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE); return 0; }
            if (ccx >= closeX && ccx < closeX + bw) { PostMessageW(hwnd, WM_CLOSE, 0, 0); return 0; }
        }
        if (my >= 0 && my <= g_titleH) {
            int vpL = tab_viewport_l(), vpR = tab_viewport_r();
            if (tab_overflow()) {
                int cov = tab_cover_w();
                if (mx >= vpL && mx < vpL + cov) {
                    g_tabOffPx -= 3 * g_tabW; if (g_tabOffPx < 0) g_tabOffPx = 0; redraw(); return 0;
                }
                if (mx >= vpR - cov && mx < vpR) {
                    int max = tab_max_off();
                    g_tabOffPx += 3 * g_tabW; if (g_tabOffPx > max) g_tabOffPx = max; redraw(); return 0;
                }
            }
            if (ccx >= S10(4152) && ccx < S10(4152) + S10(320) && my >= S10(152) && my <= S10(392)) {
                new_tab(); return 0;
            }
            int close = 0;
            int ti = hit_tab(mx, my, &close);
            if (ti >= 0) {
                if (close) close_tab(ti);
                else {
                    select_tab(ti);
                    g_tabDragIdx = ti;
                    g_tabDragStartX = mx;
                    SetCapture(hwnd);
                }
            }
            return 0;
        }
        if (my >= g_menuY && my <= g_editorTop) {
            int mid = menu_bar_hit(mx, my);
            if (mid >= 0) { g_menuOpen = mid; g_menuHover = -1; redraw(); return 0; }
            if (ccx >= S10(3320) && ccx < S10(3640)) {
                ensure_active_loaded();
                wrap_selection_markers(&g_tabs[g_active], "**");
                return 0;
            }
            if (ccx >= S10(3640) && ccx < S10(3960)) {
                ensure_active_loaded();
                wrap_selection_markers(&g_tabs[g_active], "*");
                return 0;
            }
            return 0;
        }
        if (my >= g_editorTop && my < g_editorBottom) {
            ensure_active_loaded();
            if (g_hsActive && mx >= g_hsTrackX && mx < g_hsTrackX + g_hsTrackW &&
                my >= g_hsTrackY && my < g_hsTrackY + g_hsTrackH) {
                Tab* t = &g_tabs[g_active];
                scrollbar_refresh(t);
                if (g_hsActive) {
                    if (mx >= g_hsThumbX && mx < g_hsThumbX + g_hsThumbW) {
                        g_hsDragging = 1;
                        g_hsDragOff = mx - g_hsThumbX;
                        SetCapture(hwnd);
                    } else {
                        u32 target;
                        if (mx < g_hsThumbX)
                            target = g_hsLeftCol > (u32)g_hsVisCols ? g_hsLeftCol - (u32)g_hsVisCols : 0;
                        else
                            target = g_hsLeftCol + (u32)g_hsVisCols;
                        set_left_col(t, target);
                        redraw();
                    }
                    return 0;
                }
            }
            if (g_sbActive && mx >= g_sbTrackX - S(4) && mx < g_sbTrackX + g_sbTrackW + S(4) &&
                my >= g_sbTrackY && my < g_sbTrackY + g_sbVis * g_lineH) {
                Tab* t = &g_tabs[g_active];
                scrollbar_refresh(t);
                if (g_sbActive) {
                    if (my >= g_sbThumbY && my < g_sbThumbY + g_sbThumbH) {
                        g_sbDragging = 1;
                        g_sbDragOff = my - g_sbThumbY;
                        SetCapture(hwnd);
                    } else {
                        u32 target;
                        if (my < g_sbThumbY)
                            target = g_sbTopRow > (u32)g_sbVis ? g_sbTopRow - (u32)g_sbVis : 0;
                        else
                            target = g_sbTopRow + (u32)g_sbVis;
                        set_top_visual_row(t, target);
                        redraw();
                    }
                    return 0;
                }
            }
            if (g_lastDblTime) {
                DWORD now = GetTickCount();
                int dx = mx - g_lastDblX; if (dx < 0) dx = -dx;
                int dy = my - g_lastDblY; if (dy < 0) dy = -dy;
                if (now - g_lastDblTime <= (DWORD)GetDoubleClickTime() && dx <= 4 && dy <= 4) {
                    Tab* t = &g_tabs[g_active];
                    if (t->loaded) {
                        u32 pos = editor_pos_from_mouse(mx, my);
                        u32 ls = pt_line_start(&t->pt, pos);
                        u32 le = pt_line_end(&t->pt, ls, 0);
                        t->anchor = ls; t->caret = le;
                        g_lastDblTime = 0;
                        scroll_to_caret(t);
                        redraw();
                        g_dragX = mx; g_dragY = my;
                        g_dragging = 1;
                        SetCapture(hwnd);
                        SetTimer(hwnd, 4, 50, 0);
                        return 0;
                    }
                }
                g_lastDblTime = 0;
            }
            click_editor(mx, my, (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0);
            if (g_findMode) { g_findFocus = -1; g_findAnchor = g_findCursor; g_replaceAnchor = g_replaceCursor; }
            g_dragX = mx; g_dragY = my;
            g_dragging = 1;
            SetCapture(hwnd);
            SetTimer(hwnd, 4, 50, 0);
            return 0;
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (g_fieldDragging) { g_fieldDragging = 0; ReleaseCapture(); return 0; }
        if (g_tabDragIdx >= 0) { g_tabDragIdx = -1; ReleaseCapture(); return 0; }
        if (g_hsDragging) { g_hsDragging = 0; ReleaseCapture(); redraw(); return 0; }
        if (g_sbDragging) { g_sbDragging = 0; ReleaseCapture(); redraw(); return 0; }
        if (g_dragging) { g_dragging = 0; KillTimer(hwnd, 4); ReleaseCapture(); }
        return 0;
    case WM_MBUTTONDOWN: {
        if (g_dlgActive || g_tabCount <= 0) return 0;
        int mx = (short)(lp & 0xFFFF), my = (short)((lp >> 16) & 0xFFFF);
        int close = 0;
        int ti = hit_tab(mx, my, &close);
        if (ti >= 0) close_tab(ti);
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (g_dragging) { g_dragging = 0; KillTimer(hwnd, 4); }
        g_fieldDragging = 0;
        g_sbDragging = 0;
        g_hsDragging = 0;
        g_tabDragIdx = -1;
        return 0;
    case WM_RBUTTONDOWN: {
        if (g_dlgActive || g_tabCount <= 0) return 0;
        int mx = (short)(lp & 0xFFFF), my = (short)((lp >> 16) & 0xFFFF);
        if (my >= 0 && my <= g_titleH) {
            int close = 0;
            int ti = hit_tab(mx, my, &close);
            if (ti >= 0) {
                select_tab(ti);
                g_ctxX = mx; g_ctxY = my;
                g_menuOpen = M_TABCTX; g_menuHover = -1;
                redraw();
            }
            return 0;
        }
        if (my < g_editorTop || my >= g_editorBottom) return 0;
        ensure_active_loaded();
        if (g_findMode) { g_findFocus = -1; g_findAnchor = g_findCursor; g_replaceAnchor = g_replaceCursor; }
        Tab* t = &g_tabs[g_active];
        u32 pos = editor_pos_from_mouse(mx, my);
        u32 a = t->anchor < t->caret ? t->anchor : t->caret;
        u32 c = t->anchor < t->caret ? t->caret : t->anchor;
        if (t->anchor == t->caret || pos < a || pos > c) {
            t->anchor = pos;
            t->caret = pos;
        }
        g_ctxX = mx; g_ctxY = my;
        g_menuOpen = M_CTX; g_menuHover = -1;
        redraw();
        return 0;
    }
    case WM_MOUSEMOVE: {
        int mx = (short)(lp & 0xFFFF);
        int my = (short)((lp >> 16) & 0xFFFF);
        if (g_menuOpen) {
            int idx = menu_popup_hit(mx, my);
            if (idx != g_menuHover) { g_menuHover = idx; redraw(); }
        }
        if (g_findMode) {
            int hit = find_hit_control(mx, my);
            int hov = -1;
            if (hit >= 0 && hit < 4) hov = hit;
            else if (hit == 102) hov = 102;
            else if (hit == 103) hov = 103;
            if (hov != g_findHover) { g_findHover = hov; redraw(); }
        }
        if (g_fieldDragging && (wp & MK_LBUTTON) && g_findMode) {
            int w = g_fieldDragWhich;
            int* anc = fld_anc(w);
            int saved = *anc;
            set_field_cursor_from_x(w, mx);
            *anc = saved;
            redraw();
            return 0;
        }
        if (g_tabDragIdx >= 0 && (wp & MK_LBUTTON) && g_tabCount > 1) {
            int dx = mx - g_tabDragStartX;
            if (dx < 0) dx = -dx;
            if (dx > S(8)) {
                int target = (mx - (g_ox + S10(464)) + g_tabOffPx) / g_tabW;
                if (target < 0) target = 0;
                if (target >= g_tabCount) target = g_tabCount - 1;
                if (target != g_tabDragIdx) {
                    move_tab_index(g_tabDragIdx, target);
                    g_tabDragIdx = target;
                    g_tabDragStartX = mx;
                }
            }
            return 0;
        }
        if (g_hsDragging && g_tabCount > 0) {
            Tab* t = &g_tabs[g_active];
            if (t->loaded && g_hsActive) {
                int minX = g_hsTrackX;
                int maxX = g_hsTrackX + g_hsTrackW - g_hsThumbW;
                int thumbX = mx - g_hsDragOff;
                if (thumbX < minX) thumbX = minX;
                if (thumbX > maxX) thumbX = maxX;
                u32 maxLeft = g_hsTotalCols > (u32)g_hsVisCols ? g_hsTotalCols - (u32)g_hsVisCols : 0;
                u32 target = 0;
                if (maxLeft > 0 && maxX > minX)
                    target = (u32)((u64)maxLeft * (u32)(thumbX - minX) / (u32)(maxX - minX));
                set_left_col(t, target);
                redraw();
            }
            return 0;
        }
        if (g_sbDragging && g_tabCount > 0) {
            Tab* t = &g_tabs[g_active];
            if (t->loaded && g_sbActive) {
                int trackH = g_sbVis * g_lineH;
                int minY = g_sbTrackY;
                int maxY = g_sbTrackY + trackH - g_sbThumbH;
                int thumbTop = my - g_sbDragOff;
                if (thumbTop < minY) thumbTop = minY;
                if (thumbTop > maxY) thumbTop = maxY;
                u32 maxTop = g_sbTotalRows > (u32)g_sbVis ? g_sbTotalRows - (u32)g_sbVis : 0;
                u32 target = 0;
                if (maxTop > 0 && maxY > minY)
                    target = (u32)((u64)maxTop * (u32)(thumbTop - minY) / (u32)(maxY - minY));
                set_top_visual_row(t, target);
                redraw();
            }
            return 0;
        }
        if (g_dragging && (wp & MK_LBUTTON) && g_tabCount > 0) {
            g_dragX = mx; g_dragY = my;
            drag_select_step(mx, my);
        }
        int sbHov = 0;
        if (g_sbActive && !g_menuOpen && !g_findMode && !g_dragging && !g_sbDragging) {
            if (mx >= g_sbTrackX - S(4) && mx < g_sbTrackX + g_sbTrackW + S(4) &&
                my >= g_sbTrackY && my < g_sbTrackY + g_sbVis * g_lineH) sbHov = 1;
        }
        if (sbHov != g_sbHover) { g_sbHover = sbHov; redraw(); }
        int hsbHov = 0;
        if (g_hsActive && !g_menuOpen && !g_findMode && !g_dragging && !g_sbDragging && !g_hsDragging) {
            if (mx >= g_hsTrackX && mx < g_hsTrackX + g_hsTrackW &&
                my >= g_hsTrackY && my < g_hsTrackY + g_hsTrackH) hsbHov = 1;
        }
        if (hsbHov != g_hsHover) { g_hsHover = hsbHov; redraw(); }
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        int mx = (short)(lp & 0xFFFF);
        int my = (short)((lp >> 16) & 0xFFFF);
        if (g_findMode) {
            FindLayout fl;
            find_layout(&fl);
            int w = -1;
            if (find_hit_rect(fl.in1, mx, my)) w = 0;
            else if (g_findMode == 2 && find_hit_rect(fl.in2, mx, my)) w = 1;
            if (w >= 0) {
                g_findFocus = w;
                set_field_cursor_from_x(w, mx);
                fld_clamp(w);
                wchar_t* field = fld_str(w);
                int len = *fld_len(w);
                int cur = *fld_cur(w);
                int a = cur, c = cur;
                if (c < len && wc_is_word(field[c])) {
                    while (a > 0 && wc_is_word(field[a - 1])) a--;
                    while (c < len && wc_is_word(field[c])) c++;
                } else if (a > 0 && wc_is_word(field[a - 1])) {
                    while (a > 0 && wc_is_word(field[a - 1])) a--;
                    while (c < len && wc_is_word(field[c])) c++;
                }
                *fld_anc(w) = a;
                *fld_cur(w) = c;
                redraw();
                return 0;
            }
        }
        if (my >= 0 && my <= g_titleH && !g_dlgActive) {
            int close = 0;
            if (hit_tab(mx, my, &close) < 0 && my >= S10(96) && my <= S10(392)) new_tab();
            return 0;
        }
        if (my >= g_editorTop && my < g_editorBottom) {
            ensure_active_loaded();
            select_word_at_mouse(mx, my);
            g_lastDblTime = GetTickCount();
            g_lastDblX = mx; g_lastDblY = my;
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        int delta = (short)((wp >> 16) & 0xFFFF);
        if (GetAsyncKeyState(VK_CONTROL) & 0x8000) {
            set_zoom(g_zoom + (delta > 0 ? 10 : -10));
            return 0;
        }
        if (g_tabCount > 0 && tab_overflow()) {
            POINT pt;
            pt.x = (short)(lp & 0xFFFF);
            pt.y = (short)((lp >> 16) & 0xFFFF);
            ScreenToClient(g_hwnd, &pt);
            if (pt.y >= 0 && pt.y <= g_titleH) {
                g_tabOffPx += (delta > 0 ? -3 : 3) * g_tabW;
                int max = tab_max_off();
                if (g_tabOffPx < 0) g_tabOffPx = 0;
                if (g_tabOffPx > max) g_tabOffPx = max;
                redraw();
                return 0;
            }
        }
        if ((GetAsyncKeyState(VK_SHIFT) & 0x8000) && g_tabCount > 0 && !g_wordWrap) {
            Tab* t = &g_tabs[g_active];
            if (t->loaded) {
                int step = delta / 120 * 3;
                int col = (int)t->hOffsetCol - step;
                if (col < 0) col = 0;
                t->hOffsetCol = (u32)col;
                redraw();
            }
            return 0;
        }
        wheel_scroll(delta / 120 * 3);
        return 0;
    }
    case WM_CHAR: {
        if (g_findMode && g_findFocus >= 0) {
            wchar_t wc = (wchar_t)wp;
            if (g_skipFindCtrlChar) {
                g_skipFindCtrlChar = 0;
                if (wc < 32) return 0;
            }
            int w = g_findFocus;
            fld_clamp(w);
            wchar_t* field = fld_str(w);
            int* len = fld_len(w);
            int* cur = fld_cur(w);
            int* anc = fld_anc(w);
            if (wc == 8) {
                if (*cur != *anc) {
                    fld_push_undo(w);
                    fld_delete_sel(w);
                } else if (*cur > 0) {
                    fld_push_undo(w);
                    int ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
                    int p = *cur;
                    if (ctrl) {
                        while (p > 0 && field[p - 1] == L' ') p--;
                        while (p > 0 && field[p - 1] != L' ') p--;
                    } else p--;
                    if (p < *cur) {
                        memmove_(&field[p], &field[*cur], (size_t)(*len - *cur + 1) * sizeof(wchar_t));
                        *len -= *cur - p;
                        *cur = p;
                        *anc = p;
                        field[*len] = 0;
                    }
                }
            } else if (wc >= 32 && wc != 127) {
                if (*cur != *anc || *len < 255) fld_push_undo(w);
                if (*cur != *anc) fld_delete_sel(w);
                if (*len < 255) {
                    memmove_(&field[*cur + 1], &field[*cur], (size_t)(*len - *cur + 1) * sizeof(wchar_t));
                    field[*cur] = wc;
                    (*cur)++;
                    (*len)++;
                    *anc = *cur;
                    field[*len] = 0;
                }
            }
            redraw();
            return 0;
        }
        if (g_tabCount <= 0) return 0;
        ensure_active_loaded();
        Tab* t = &g_tabs[g_active];
        wchar_t wc = (wchar_t)wp;
        int ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        if (wc == 8) { if (ctrl) delete_word_left(t); else backspace(t); }
        else if (wc == 13 || wc == 9 || wc >= 32) {
            if (wc == 13 || wc == 9 || wc >= 32) insert_wchar(t, wc);
        }
        return 0;
    }
    case WM_SYSKEYDOWN:
        if (!g_dlgActive) {
            int mid = 0;
            if (wp == 'F') mid = M_FILE;
            else if (wp == 'E') mid = M_EDIT;
            else if (wp == 'V') mid = M_VIEW;
            else if (wp == VK_F10 && !(GetAsyncKeyState(VK_SHIFT) & 0x8000)) mid = M_FILE;
            if (mid) {
                g_menuOpen = (g_menuOpen == mid) ? 0 : mid;
                g_menuHover = -1;
                redraw();
                return 0;
            }
        }
        break;
    case WM_KEYDOWN: {
        if (g_menuOpen) {
            if (wp == VK_ESCAPE) { g_menuOpen = 0; g_menuHover = -1; redraw(); return 0; }
            int count = 0;
            const MenuItemDef* items = menu_items(g_menuOpen, &count);
            if (count > 0 && (wp == VK_DOWN || wp == VK_UP)) {
                if (g_menuHover < 0) g_menuHover = (wp == VK_DOWN) ? 0 : count - 1;
                else g_menuHover = (g_menuHover + (wp == VK_DOWN ? 1 : count - 1)) % count;
                redraw();
                return 0;
            }
            if (count > 0 && wp == VK_RETURN) {
                if (g_menuHover >= 0 && g_menuHover < count) {
                    int act = items[g_menuHover].act;
                    g_menuOpen = 0; g_menuHover = -1;
                    if (act) menu_execute(act);
                    redraw();
                }
                return 0;
            }
            if (wp == VK_LEFT || wp == VK_RIGHT) {
                static const int barIds[6] = { M_FILE, M_EDIT, M_VIEW, M_H1, M_LIST, M_MORE };
                int cur = -1;
                for (int i = 0; i < 6; i++) if (barIds[i] == g_menuOpen) cur = i;
                if (cur >= 0) {
                    cur = (cur + (wp == VK_RIGHT ? 1 : 5)) % 6;
                    g_menuOpen = barIds[cur];
                    g_menuHover = -1;
                    redraw();
                }
                return 0;
            }
        }
        int ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        int shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        if (g_findMode) {
            if (wp == VK_ESCAPE) { close_find(); return 0; }
            if (wp == VK_F3) { find_step(shift ? -1 : 1); return 0; }
            if (ctrl && wp == 'F') { g_skipFindCtrlChar = 1; if (g_findMode != 1) open_find(1); else { if (g_findFocus < 0) { g_findAnchor = 0; g_findCursor = g_findLen; } g_findFocus = 0; redraw(); } return 0; }
            if (ctrl && wp == 'H') { g_skipFindCtrlChar = 1; if (g_findMode != 2) open_find(2); else { if (g_findFocus < 0) { g_findAnchor = 0; g_findCursor = g_findLen; } g_findFocus = 0; redraw(); } return 0; }
            if (g_findFocus >= 0) {
                int w = g_findFocus;
                fld_clamp(w);
                if (wp == VK_RETURN) { if (shift) find_step(-1); else find_enter_key(); return 0; }
                if (wp == VK_TAB) {
                    if (g_findMode == 2) {
                        g_findFocus = 1 - g_findFocus;
                        fld_clamp(g_findFocus);
                        *fld_anc(g_findFocus) = *fld_cur(g_findFocus);
                        redraw();
                    }
                    return 0;
                }
                if (ctrl && wp == 'V') { paste_find_field(); return 0; }
                if (ctrl && wp == 'A') { *fld_anc(w) = 0; *fld_cur(w) = *fld_len(w); redraw(); return 0; }
                if (ctrl && wp == 'C') { fld_copy_sel(w); return 0; }
                if (ctrl && wp == 'X') {
                    if (*fld_anc(w) != *fld_cur(w)) fld_push_undo(w);
                    fld_copy_sel(w); fld_delete_sel(w); redraw(); return 0;
                }
                if (ctrl && wp == 'Z') { if (shift) fld_redo(w); else fld_undo(w); redraw(); return 0; }
                if (ctrl && wp == 'Y') { fld_redo(w); redraw(); return 0; }
                wchar_t* field = fld_str(w);
                int* len = fld_len(w);
                int* cur = fld_cur(w);
                int* anc = fld_anc(w);
                if (wp == VK_LEFT) {
                    if (*cur != *anc && !shift) {
                        *cur = *cur < *anc ? *cur : *anc;
                    } else if (*cur > 0) {
                        if (ctrl) {
                            while (*cur > 0 && field[*cur - 1] == L' ') (*cur)--;
                            while (*cur > 0 && field[*cur - 1] != L' ') (*cur)--;
                        } else (*cur)--;
                    }
                    if (!shift) *anc = *cur;
                    redraw(); return 0;
                }
                if (wp == VK_RIGHT) {
                    if (*cur != *anc && !shift) {
                        *cur = *cur > *anc ? *cur : *anc;
                    } else if (*cur < *len) {
                        if (ctrl) {
                            while (*cur < *len && field[*cur] == L' ') (*cur)++;
                            while (*cur < *len && field[*cur] != L' ') (*cur)++;
                        } else (*cur)++;
                    }
                    if (!shift) *anc = *cur;
                    redraw(); return 0;
                }
                if (wp == VK_HOME) { *cur = 0; if (!shift) *anc = 0; redraw(); return 0; }
                if (wp == VK_END) { *cur = *len; if (!shift) *anc = *cur; redraw(); return 0; }
                if (wp == VK_DELETE) {
                    if (*cur != *anc) {
                        fld_push_undo(w);
                        fld_delete_sel(w);
                    } else if (*cur < *len) {
                        fld_push_undo(w);
                        int p = *cur + 1;
                        if (ctrl) {
                            p = *cur;
                            while (p < *len && field[p] == L' ') p++;
                            while (p < *len && field[p] != L' ') p++;
                        }
                        if (p > *len) p = *len;
                        memmove_(&field[*cur], &field[p], (size_t)(*len - p + 1) * sizeof(wchar_t));
                        *len -= p - *cur;
                        *anc = *cur;
                        field[*len] = 0;
                    }
                    redraw();
                    return 0;
                }
                if (!ctrl) return 0;
            }
        }
        if (g_tabCount <= 0) return 0;
        ensure_active_loaded();
        Tab* t = &g_tabs[g_active];
        if (ctrl) {
            switch (wp) {
            case 'N': case 'T': new_tab(); return 0;
            case VK_OEM_PLUS: case VK_ADD: set_zoom(g_zoom + 10); return 0;
            case VK_OEM_MINUS: case VK_SUBTRACT: set_zoom(g_zoom - 10); return 0;
            case '0': case VK_NUMPAD0: set_zoom(100); return 0;
            case 'O': open_file_dialog(); return 0;
            case 'R': reload_tab(t); return 0;
            case 'P': print_tab(t); return 0;
            case 'S': tab_save(t, shift); update_window_title(); redraw(); return 0;
            case 'W': close_tab(g_active); return 0;
            case VK_TAB:
                if (g_tabCount > 1) select_tab((g_active + (shift ? g_tabCount - 1 : 1)) % g_tabCount);
                return 0;
            case VK_INSERT: copy_selection(t, 0); return 0;
            case 'A':
                t->anchor = 0; t->caret = t->pt.total; ensure_caret_visible_and_redraw(); return 0;
            case 'C': copy_selection(t, 0); return 0;
            case 'X': copy_selection(t, 1); return 0;
            case 'V': paste_clipboard(t); return 0;
            case 'F': g_skipFindCtrlChar = 1; open_find(1); return 0;
            case 'H': g_skipFindCtrlChar = 1; open_find(2); return 0;
            case 'Z': if (shift) tab_redo(t); else tab_undo(t); ensure_caret_visible_and_redraw(); return 0;
            case 'Y': tab_redo(t); ensure_caret_visible_and_redraw(); return 0;
            case VK_HOME: set_caret(t, 0, shift); return 0;
            case VK_END: set_caret(t, t->pt.total, shift); return 0;
            case VK_LEFT: move_word_left_right(t, -1, shift); return 0;
            case VK_RIGHT: move_word_left_right(t, 1, shift); return 0;
            case VK_DELETE: delete_word_right(t); return 0;
            }
            return 0;
        }
        switch (wp) {
        case VK_F3: find_step(shift ? -1 : 1); return 0;
        case VK_F5: insert_datetime(t); return 0;
        case VK_LEFT: move_left_right(t, -1, shift); return 0;
        case VK_RIGHT: move_left_right(t, 1, shift); return 0;
        case VK_UP: move_line(t, -1, shift); return 0;
        case VK_DOWN: move_line(t, 1, shift); return 0;
        case VK_HOME: {
            if (g_wordWrap) { home_end_visual(t, 0, shift); return 0; }
            u32 ls = pt_line_start(&t->pt, t->caret);
            set_caret(t, ls, shift); return 0;
        }
        case VK_END: {
            if (g_wordWrap) { home_end_visual(t, 1, shift); return 0; }
            u32 le = pt_line_end(&t->pt, pt_line_start(&t->pt, t->caret), 0);
            set_caret(t, le, shift); return 0;
        }
        case VK_DELETE: if (shift) copy_selection(t, 1); else delete_forward(t); return 0;
        case VK_INSERT: if (shift) paste_clipboard(t); return 0;
        case VK_PRIOR: move_page(t, -1, shift); return 0;
        case VK_NEXT: move_page(t, 1, shift); return 0;
        }
        return 0;
    }
    case WM_CLOSE:
        if (!g_closing) {
            for (int i = 0; i < g_tabCount; i++) {
                Tab* t = &g_tabs[i];
                if (!t->dirty) continue;
                int r = ask_save_changes_panel(t->title);
                if (r == IDCANCEL) return 0;
                if (r == IDYES) {
                    int prev = g_active;
                    g_active = i;
                    if (!tab_save(t, 0)) { g_active = prev; return 0; }
                    g_active = prev;
                }
            }
            g_closing = 1;
            if (g_needSessionSave) save_session();
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ---------------- entry ---------------- */
static void parse_command_line(void) {
    g_cliCount = 0;
    const wchar_t* cmd = GetCommandLineW();
    if (!cmd) return;
    const wchar_t* p = cmd;
    int argIndex = 0;
    while (*p) {
        while (*p == L' ' || *p == L'\t') p++;
        if (!*p) break;
        wchar_t arg[PATH_CAP];
        u32 n = 0;
        if (*p == L'"') {
            p++;
            while (*p && *p != L'"' && n + 1 < PATH_CAP) arg[n++] = *p++;
            if (*p == L'"') p++;
        } else {
            while (*p && *p != L' ' && *p != L'\t' && n + 1 < PATH_CAP) arg[n++] = *p++;
        }
        arg[n] = 0;
        if (argIndex > 0) {
            if (arg[0] == L'-' && arg[1] == L'z' && arg[2] == 0) {
                /* skip -z marker from IFEO redirect; also skip following notepad.exe token if present */
                while (*p == L' ' || *p == L'\t') p++;
                if (*p) {
                    wchar_t next[256]; u32 nn = 0;
                    const wchar_t* q = p;
                    if (*q == L'"') { q++; while (*q && *q != L'"' && nn + 1 < 256) next[nn++] = *q++; if (*q == L'"') q++; }
                    else { while (*q && *q != L' ' && *q != L'\t' && nn + 1 < 256) next[nn++] = *q++; }
                    next[nn] = 0;
                    const wchar_t* base = next;
                    for (const wchar_t* z = next; *z; z++) if (*z == L'\\' || *z == L'/') base = z + 1;
                    /* if next token is notepad.exe, discard it */
                    if (wcs_eq_i(base, L"notepad.exe")) p = q;
                }
                argIndex++;
                continue;
            }
            if (arg[0] && g_cliCount < MAX_CLI_FILES) {
                wcopy(g_cliFiles[g_cliCount++], arg, PATH_CAP);
            }
        }
        argIndex++;
    }
}

static int wcs_eq_i(const wchar_t* a, const wchar_t* b) {
    while (*a && *b) {
        wchar_t ca = *a, cb = *b;
        if (ca >= L'A' && ca <= L'Z') ca += 32;
        if (cb >= L'A' && cb <= L'Z') cb += 32;
        if (ca != cb) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

static void clamp_restored_rect(int* x, int* y, int* w, int* h) {
    RECT rc;
    rc.left = *x; rc.top = *y; rc.right = *x + *w; rc.bottom = *y + *h;
    HMONITOR mon = MonitorFromRect(&rc, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return;
    int waL = mi.rcWork.left, waT = mi.rcWork.top;
    int waR = mi.rcWork.right, waB = mi.rcWork.bottom;
    int waW = waR - waL, waH = waB - waT;
    if (waW < 200 || waH < 200) return;
    if (*w > waW) *w = waW;
    if (*h > waH) *h = waH;
    if (*w < 320) *w = 320;
    if (*h < 240) *h = 240;
    int l = *x, t = *y, r = l + *w, b = t + *h;
    int visW = (r < waR ? r : waR) - (l > waL ? l : waL);
    int visH = (b < waB ? b : waB) - (t > waT ? t : waT);
    if (visW < 120 || visH < 80) {
        *x = waL + (waW - *w) / 2;
        *y = waT + (waH - *h) / 2;
    } else {
        if (*x < waL) *x = waL;
        if (*y < waT) *y = waT;
        if (*x + *w > waR) *x = waR - *w;
        if (*y + *h > waB) *y = waB - *h;
    }
}

static int app_run(void) {
    g_inst = GetModuleHandleW(0);
    load_session();
    parse_command_line();
    for (int i = 0; i < g_cliCount; i++) open_path_in_tab(g_cliFiles[i]);

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = g_inst;
    wc.hCursor = LoadCursorW(0, IDC_IBEAM);
    wc.hIcon = LoadIconW(g_inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    wc.lpszClassName = L"NativeNotepadWnd";
    RegisterClassExW(&wc);

    int dpi = GetDpiForSystem();
    int winW = MulDiv(6384, dpi, 960);
    int winH = MulDiv(6272, dpi, 960);
    int wx = CW_USEDEFAULT, wy = CW_USEDEFAULT;
    if (g_haveSavedRect) {
        wx = g_savedX; wy = g_savedY; winW = g_savedW; winH = g_savedH;
        clamp_restored_rect(&wx, &wy, &winW, &winH);
    }
    DWORD style = WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN;
    g_hwnd = CreateWindowExW(0, L"NativeNotepadWnd", L"Notepad", style, wx, wy, winW, winH, 0, 0, g_inst, 0);
    if (!g_hwnd) return 1;
    g_needSessionSave = 1;
    schedule_session_save();
    update_window_title();
    ShowWindow(g_hwnd, g_startMaximized ? SW_SHOWMAXIMIZED : SW_SHOW);
    UpdateWindow(g_hwnd);
    SetFocus(g_hwnd);
    MSG msg;
    while (GetMessageW(&msg, 0, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

void __stdcall entry(void) {
    int r = app_run();
    ExitProcess((UINT)r);
}
