/*
 * fw_resolve.h: find the stock hook points at run time, whatever protocol pack the dongle runs.
 *
 * Nothing here is a fixed address. Exported functions are found by name; the rest is found by what the
 * stock code does (the string it prints, the function it calls, the data it touches). Every result must
 * be unique and pass a structural check, otherwise it is reported as "not found" and the caller leaves
 * that feature off. Works for both pack layouts: one big sdDongle, or a thin sdDongle plus libSd*.so.
 *
 * ELF32 little-endian MIPS32 (Ingenic X1600, glibc). Header-only; include it once per shared library.
 */
#ifndef FW_RESOLVE_H
#define FW_RESOLVE_H

#include <dlfcn.h>
#include <link.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define FW_UNUSED __attribute__((unused))

/* ---------- mapped module ---------- */

typedef struct {
    uintptr_t probe;              /* in: any address inside the module, or 0 for the main program */
    uintptr_t base;
    uintptr_t rx_lo, rx_hi;       /* executable segment: code and, on these builds, .rodata */
    uintptr_t rw_lo, rw_hi;       /* writable segment including .bss */
    uintptr_t rw_file_hi;
    int       found;
} FwMod;

static int fw_mod_cb(struct dl_phdr_info *info, size_t sz, void *arg) {
    (void)sz;
    FwMod *m = (FwMod *)arg;
    FwMod t;
    memset(&t, 0, sizeof(t));
    int hit = (m->probe == 0); /* the main program is always reported first */
    for (int i = 0; i < info->dlpi_phnum; i++) {
        const ElfW(Phdr) *p = &info->dlpi_phdr[i];
        if (p->p_type != PT_LOAD) continue;
        uintptr_t lo = info->dlpi_addr + p->p_vaddr, hi = lo + p->p_memsz;
        if (m->probe >= lo && m->probe < hi) hit = 1;
        if ((p->p_flags & PF_X) && !t.rx_lo) { t.rx_lo = lo; t.rx_hi = lo + p->p_filesz; }
        if ((p->p_flags & PF_W) && !t.rw_lo) { t.rw_lo = lo; t.rw_hi = hi; t.rw_file_hi = lo + p->p_filesz; }
    }
    if (!hit) return 0;
    t.probe = m->probe;
    t.base = info->dlpi_addr;
    t.found = (t.rx_lo != 0);
    *m = t;
    return 1;
}

static FW_UNUSED int fw_module(FwMod *m, const void *inside) {
    memset(m, 0, sizeof(*m));
    m->probe = (uintptr_t)inside;
    dl_iterate_phdr(fw_mod_cb, m);
    return m->found ? 0 : -1;
}

static int fw_in_rx(const FwMod *m, uintptr_t a, size_t n) { return a >= m->rx_lo && a < m->rx_hi && n <= m->rx_hi - a; }
static int fw_in_rw(const FwMod *m, uintptr_t a, size_t n) { return a >= m->rw_lo && a < m->rw_hi && n <= m->rw_hi - a; }

/* Make only the pages holding [addr, addr+len) writable (on=1) or read+execute again (on=0). Never more: in a thin
 * sdDongle the page after the last code page is .data, which must stay writable. */
static FW_UNUSED int fw_protect(uintptr_t addr, size_t len, int on) {
    uintptr_t lo = addr & ~(uintptr_t)4095u, hi = (addr + len + 4095u) & ~(uintptr_t)4095u;
    return mprotect((void *)lo, hi - lo, on ? PROT_READ | PROT_WRITE | PROT_EXEC : PROT_READ | PROT_EXEC);
}

/* Size of an exported function, 0 if unknown */
static FW_UNUSED size_t fw_sym_size(uintptr_t fn) {
    Dl_info di;
    const ElfW(Sym) *s = NULL;
    if (!dladdr1((void *)fn, &di, (void **)&s, RTLD_DL_SYMENT) || !s) return 0;
    return (uintptr_t)di.dli_saddr == fn ? (size_t)s->st_size : 0;
}

/* Address of a string constant. whole=1: it must be the complete C string, else only its beginning.
 * Returns 0 if absent or if there is more than one. */
static FW_UNUSED uintptr_t fw_find_str(const FwMod *m, const char *s, int whole) {
    size_t n = strlen(s), cmp = n + (whole ? 1 : 0);
    uintptr_t hit = 0;
    const char *p = (const char *)m->rx_lo, *end = (const char *)m->rx_hi;
    while (p < end && (size_t)(end - p) >= cmp) {
        p = (const char *)memmem(p, (size_t)(end - p), s, cmp);
        if (!p) break;
        if (p > (const char *)m->rx_lo && p[-1] == '\0') {
            if (hit) return 0;
            hit = (uintptr_t)p;
        }
        p++;
    }
    return hit;
}

/* ---------- MIPS32 helpers ---------- */

#define FW_OP(i)   ((i) >> 26)
#define FW_RS(i)   (((i) >> 21) & 31u)
#define FW_RT(i)   (((i) >> 16) & 31u)
#define FW_RD(i)   (((i) >> 11) & 31u)
#define FW_FN(i)   ((i) & 63u)
#define FW_SIMM(i) ((int32_t)(int16_t)((i) & 0xffffu))
#define FW_LO(a)   ((uint32_t)(a) & 0xffffu)
#define FW_HI(a)   ((((uint32_t)(a) + 0x8000u) >> 16) & 0xffffu)

static int fw_is_jal(uint32_t i)    { return FW_OP(i) == 3; }
static int fw_is_jalr(uint32_t i)   { return FW_OP(i) == 0 && FW_FN(i) == 9; }
static int fw_is_jr(uint32_t i)     { return FW_OP(i) == 0 && FW_FN(i) == 8; }
static int fw_is_branch(uint32_t i) {
    uint32_t op = FW_OP(i);
    return op == 1 || (op >= 4 && op <= 7) || (op >= 20 && op <= 23) || (op == 17 && FW_RS(i) == 8);
}
static int fw_is_b(uint32_t i)      { return (i & 0xffff0000u) == 0x10000000u; } /* beq $0,$0 */
static uintptr_t fw_branch_to(uintptr_t pc, uint32_t i) { return pc + 4 + (uintptr_t)((int32_t)FW_SIMM(i) * 4); }
static uintptr_t fw_jal_to(uintptr_t pc, uint32_t i)    { return ((pc + 4) & 0xf0000000u) | ((i & 0x03ffffffu) << 2); }
static int fw_is_frame(uint32_t i)  { return (i & 0xffff8000u) == 0x27bd8000u; } /* addiu sp,sp,-N */

/* Register written by an instruction, -1 if none that matters */
static int fw_dest(uint32_t i) {
    uint32_t op = FW_OP(i);
    if (op == 0) return fw_is_jr(i) ? -1 : (int)FW_RD(i);
    if (op == 28 || op == 31) return op == 28 ? (int)FW_RD(i) : (FW_FN(i) == 0 || FW_FN(i) == 4 ? (int)FW_RT(i) : (int)FW_RD(i));
    if (op >= 8 && op <= 15) return (int)FW_RT(i);
    if (op >= 32 && op <= 38) return (int)FW_RT(i);
    if (op == 3) return 31;
    return -1;
}

/*
 * Build a stub that runs the first instructions of `fn` and continues after them, so the first 4 words
 * can be overwritten with a jump. Handles the PIC $gp setup and one `jal` in the last slot. Returns the
 * number of words written (at most 13), or -1 if the start of the function cannot be moved safely.
 */
static FW_UNUSED int fw_make_stub(uint32_t *out, uintptr_t fn, size_t fn_size) {
    const uint32_t *w = (const uint32_t *)fn;
    uint32_t used = 0;
    int n = 0, take = 4, call = fw_is_jal(w[3]);
    if (call) take = 5;
    for (int k = 0; k < take; k++) {
        if (call && k == 3) continue;
        if (fw_is_branch(w[k]) || fw_is_jr(w[k]) || fw_is_jalr(w[k]) || FW_OP(w[k]) == 2 || FW_OP(w[k]) == 3) return -1;
        int d = fw_dest(w[k]);
        if (d > 0) used |= 1u << d;
    }
    /* nothing may jump back into the words we are going to overwrite */
    for (size_t k = 4; k + 1 < fn_size / 4; k++) {
        if (!fw_is_branch(w[k])) continue;
        uintptr_t t = fw_branch_to(fn + 4 * k, w[k]);
        if (t > fn && t < fn + 16) return -1;
    }
    static const uint8_t scratch[] = { 2, 3, 8, 9, 10, 11, 25 }; /* dead at function entry; t9 last, $gp may still need it */
    int r = -1;
    for (unsigned k = 0; k < sizeof(scratch); k++) {
        if (!(used & (1u << scratch[k]))) { r = scratch[k]; break; }
    }
    if (r < 0) return -1;
    out[n++] = 0x3c190000u | ((uint32_t)fn >> 16);              /* lui  t9, hi(fn): PIC code derives $gp from it */
    out[n++] = 0x37390000u | FW_LO(fn);                         /* ori  t9, t9, lo(fn) */
    for (int k = 0; k < 3; k++) out[n++] = w[k];
    if (call) {
        uint32_t t = (uint32_t)fw_jal_to(fn + 12, w[3]);
        out[n++] = 0x3c190000u | (t >> 16);
        out[n++] = 0x37390000u | FW_LO(t);
        out[n++] = 0x0320f809u;                                 /* jalr t9 */
        out[n++] = w[4];                                        /* its delay slot */
        r = 25;                                                 /* free again after a call */
    } else {
        out[n++] = w[3];
    }
    uint32_t back = (uint32_t)(fn + 4u * (uint32_t)take);
    out[n++] = 0x3c000000u | ((uint32_t)r << 16) | (back >> 16);
    out[n++] = 0x34000000u | ((uint32_t)r << 21) | ((uint32_t)r << 16) | FW_LO(back);
    out[n++] = ((uint32_t)r << 21) | 8u;                        /* jr r */
    out[n++] = 0;
    return n;
}
#define FW_STUB_WORDS 16

/* ---------- sdDongle: touch handler data ---------- */

typedef struct {
    uintptr_t cfstr_uuid, cfstr_hid_report;
    uintptr_t is_scale_y, is_scale_x, touch_h_arr, touch_w_arr, ts_uuid_arr, ts_type_arr;
} FwTouch;

#define FW_MAX_REFS 96

/* Data addresses a function refers to, through lui/addiu or through the GOT */
static int fw_collect_refs(const FwMod *m, uintptr_t fn, size_t size, uintptr_t *out, int max) {
    const uint32_t *w = (const uint32_t *)fn;
    uint32_t val[32];
    uint8_t known[32];
    int cnt = 0, clobber = 0;
    uintptr_t gp = 0;
    memset(known, 0, sizeof(known));
    if ((w[0] >> 16) == 0x3c1c && (w[1] >> 16) == 0x279c && w[2] == 0x0399e021u) {
        gp = (uint32_t)fn + ((w[0] & 0xffffu) << 16) + (uint32_t)FW_SIMM(w[1]);
    }
    for (size_t k = 0; k < size / 4; k++) {
        uint32_t i = w[k], op = FW_OP(i), rs = FW_RS(i), rt = FW_RT(i);
        int d = fw_dest(i), ok = 0;
        uint32_t v = 0;
        if (op == 15) { v = i << 16; ok = 1; }
        else if (op == 35 && rs == 28 && gp) {
            uintptr_t slot = gp + (uintptr_t)(intptr_t)FW_SIMM(i);
            if (fw_in_rw(m, slot, 4) && !(slot & 3)) { v = *(const uint32_t *)slot; ok = 1; }
        } else if (op == 9 && known[rs]) { v = val[rs] + (uint32_t)FW_SIMM(i); ok = 1; }
        else if (op == 13 && known[rs]) { v = val[rs] | (i & 0xffffu); ok = 1; }
        if (d > 0) { known[d] = (uint8_t)ok; val[d] = v; }
        if (ok && (op == 9 || op == 13) && rt != 28 && (fw_in_rx(m, v, 4) || fw_in_rw(m, v, 4))) {
            int dup = 0;
            for (int j = 0; j < cnt; j++) if (out[j] == v) dup = 1;
            if (!dup && cnt < max) out[cnt++] = v;
        }
        if (clobber) { /* after the delay slot of a call */
            for (int r = 1; r < 26; r++) if (r < 16 || r > 23) known[r] = 0;
            clobber = 0;
        }
        if (fw_is_jal(i) || fw_is_jalr(i)) clobber = 1;
    }
    return cnt;
}

static int fw_is_cfstr(const FwMod *m, uintptr_t a, const char *s) {
    size_t n = strlen(s) + 1;
    return !(a & 3) && (fw_in_rx(m, a, 8 + n) || fw_in_rw(m, a, 8 + n)) &&
           ((const uint32_t *)a)[1] == 0x7fffffffu && memcmp((const char *)a + 8, s, n) == 0;
}

static FW_UNUSED int fw_resolve_touch(uintptr_t hid_fn, FwTouch *t) {
    FwMod m;
    uintptr_t ref[FW_MAX_REFS];
    size_t size = fw_sym_size(hid_fn);
    memset(t, 0, sizeof(*t));
    if (size < 0x100 || size > 0x2000 || fw_module(&m, (void *)hid_fn) != 0) return -1;
    int n = fw_collect_refs(&m, hid_fn, size, ref, FW_MAX_REFS);
    int groups = 0;
    for (int a = 0; a < n; a++) {
        if (fw_is_cfstr(&m, ref[a], "uuid")) t->cfstr_uuid = ref[a];
        if (fw_is_cfstr(&m, ref[a], "hidReport")) t->cfstr_hid_report = ref[a];
        /* six parallel per-screen arrays, always laid out together in .bss */
        static const uint8_t off[5] = { 0x0c, 0x18, 0x28, 0x38, 0x44 };
        int have = 0;
        if (!fw_in_rw(&m, ref[a], 0x50) || ref[a] < m.rw_file_hi) continue;
        for (int k = 0; k < 5; k++)
            for (int b = 0; b < n; b++) if (ref[b] == ref[a] + off[k]) { have++; break; }
        if (have != 5) continue;
        groups++;
        t->is_scale_y  = ref[a];
        t->is_scale_x  = ref[a] + 0x0c;
        t->touch_h_arr = ref[a] + 0x18;
        t->touch_w_arr = ref[a] + 0x28;
        t->ts_uuid_arr = ref[a] + 0x38;
        t->ts_type_arr = ref[a] + 0x44;
    }
    return (groups == 1 && t->cfstr_uuid && t->cfstr_hid_report) ? 0 : -1;
}

/* ---------- libSdCommon: who changes persist.sys.link.type ---------- */

#define FW_MAX_SITES 4
typedef struct {
    uintptr_t reject_ra[FW_MAX_SITES]; /* return addresses after "wrong phone type" link changes */
    int       reject_n;
    uintptr_t switch_aa_ra;            /* return address after the CarPlay -> Android Auto switch */
} FwLinkSites;

/* Instruction of [fn, fn+size) that loads the low half of `str` into a register; 0 unless exactly one.
 * `str` and `key` are link-time addresses: PIC code adds a link-time low half to a relocated GOT page. */
static uintptr_t fw_lo_ref(uintptr_t fn, size_t size, uintptr_t str) {
    uintptr_t hit = 0;
    for (size_t k = 0; k < size / 4; k++) {
        uint32_t i = ((const uint32_t *)fn)[k];
        if (FW_OP(i) != 9 || FW_RS(i) == 0 || FW_RS(i) == 29 || (i & 0xffffu) != FW_LO(str)) continue;
        if (hit) return 0;
        hit = fn + 4 * k;
    }
    return hit;
}

/* Follow the straight path from `pc` to the next call whose first argument is `key`; returns its return address */
static uintptr_t fw_next_call_with(uintptr_t fn, size_t size, uintptr_t pc, uintptr_t key) {
    int a0_key = 0;
    for (int steps = 0; steps < 80; steps++) {
        if (pc < fn || pc + 8 > fn + size) return 0;
        uint32_t i = *(const uint32_t *)pc, slot = *(const uint32_t *)(pc + 4);
        int jump = fw_is_jalr(i) || fw_is_jal(i) || fw_is_b(i) || fw_is_branch(i);
        uint32_t eff[2] = { i, slot };
        for (int k = 0; k < (jump ? 2 : 1); k++) {
            if (FW_OP(eff[k]) == 9 && FW_RT(eff[k]) == 4 && FW_RS(eff[k]) != 0) a0_key = ((eff[k] & 0xffffu) == FW_LO(key));
            else if (fw_dest(eff[k]) == 4) a0_key = 0;
        }
        if (fw_is_jalr(i) || fw_is_jal(i)) {
            if (a0_key) return pc + 8;
            a0_key = 0;
            pc += 8;
        } else if (fw_is_b(i)) pc = fw_branch_to(pc, i);
        else if (fw_is_jr(i) || FW_OP(i) == 2) return 0;
        else pc += jump ? 8 : 4;
    }
    return 0;
}

static FW_UNUSED int fw_resolve_link_sites(uintptr_t msg_proc, FwLinkSites *s) {
    FwMod m;
    size_t size = fw_sym_size(msg_proc);
    memset(s, 0, sizeof(*s));
    if (size < 0x200 || size > 0x4000 || fw_module(&m, (void *)msg_proc) != 0) return -1;
    uintptr_t key = fw_find_str(&m, "persist.sys.link.type", 1);
    if (!key) return -1;
    key -= m.base;
    static const char *const rej[] = { "persist.suding.connect.type is set auto, so carplay can not start",
                                       "persist.suding.connect.type is set carplay, so auto can not start" };
    for (int k = 0; k < 2; k++) {
        uintptr_t str = fw_find_str(&m, rej[k], 0), at = str ? fw_lo_ref(msg_proc, size, str - m.base) : 0;
        uintptr_t ra = at ? fw_next_call_with(msg_proc, size, at, key) : 0;
        int dup = 0;
        for (int j = 0; j < s->reject_n; j++) if (s->reject_ra[j] == ra) dup = 1;
        if (ra && !dup) s->reject_ra[s->reject_n++] = ra;
        if (!ra) s->reject_n = -100; /* both must be found */
    }
    uintptr_t cur = fw_find_str(&m, "Current mode is carplay", 0), at = cur ? fw_lo_ref(msg_proc, size, cur - m.base) : 0;
    s->switch_aa_ra = at ? fw_next_call_with(msg_proc, size, at, key) : 0;
    int ok = s->reject_n > 0 && s->switch_aa_ra;
    for (int j = 0; ok && j < s->reject_n; j++) if (s->reject_ra[j] == s->switch_aa_ra) ok = 0;
    if (!ok) { memset(s, 0, sizeof(*s)); return -1; }
    return 0;
}

static FW_UNUSED int fw_is_reject_site(const FwLinkSites *s, uintptr_t ra) {
    for (int j = 0; j < s->reject_n; j++) if (s->reject_ra[j] == ra) return 1;
    return 0;
}

/* ---------- sdDongle: everything the menu hooks need ---------- */

/* Name of the function behind a $gp-relative GOT slot, NULL if it is not an external symbol */
static const char *fw_got_name(uintptr_t inside, uintptr_t slot) {
    Dl_info di;
    struct link_map *lm = NULL;
    if (!dladdr1((void *)inside, &di, (void **)&lm, RTLD_DL_LINKMAP) || !lm || !lm->l_ld) return NULL;
    uintptr_t got = 0, sym = 0, str = 0, local = 0, first = 0, total = 0;
    for (const ElfW(Dyn) *d = lm->l_ld; d->d_tag != DT_NULL; d++) {
        if (d->d_tag == DT_PLTGOT) got = d->d_un.d_ptr;
        else if (d->d_tag == DT_SYMTAB) sym = d->d_un.d_ptr;
        else if (d->d_tag == DT_STRTAB) str = d->d_un.d_ptr;
        else if (d->d_tag == DT_MIPS_LOCAL_GOTNO) local = d->d_un.d_val;
        else if (d->d_tag == DT_MIPS_GOTSYM) first = d->d_un.d_val;
        else if (d->d_tag == DT_MIPS_SYMTABNO) total = d->d_un.d_val;
    }
    /* MIPS keeps .dynamic read-only, so these are link-time addresses */
    got += lm->l_addr; sym += lm->l_addr; str += lm->l_addr;
    if (!got || slot < got + 4 * local || (slot & 3)) return NULL;
    uintptr_t n = first + (slot - got) / 4 - local;
    if (n >= total) return NULL;
    return (const char *)str + ((const ElfW(Sym) *)sym)[n].st_name;
}

/* The unnamed callback that ends the Android Auto child process: switch_board_mode(1, 3), kill, waitpid, exit */
static FW_UNUSED int fw_resolve_auto_exit(uintptr_t *lo, uintptr_t *hi) {
    static const char *const want[4] = { "switch_board_mode", "kill", "waitpid", "exit" };
    FwMod m;
    int hits = 0;
    *lo = *hi = 0;
    if (fw_module(&m, NULL) != 0) return -1;
    for (uintptr_t f = m.rx_lo; f + 0x80 <= m.rx_hi; f += 4) {
        const uint32_t *w = (const uint32_t *)f;
        if ((w[0] >> 16) != 0x3c1c || (w[1] >> 16) != 0x279c || w[2] != 0x0399e021u) continue;
        uintptr_t gp = (uint32_t)f + (w[0] << 16) + (uint32_t)FW_SIMM(w[1]);
        int k, got = 0, mode3 = 0;
        for (k = 3; k < 32 && got < 4; k++) {
            if (w[k] == 0x24050003u) mode3 = 1; /* li a1, 3 */
            if (fw_is_jr(w[k])) break;
            if (FW_OP(w[k]) != 35 || FW_RS(w[k]) != 28 || FW_RT(w[k]) != 25) continue;
            const char *nm = fw_got_name(f, gp + (uintptr_t)(intptr_t)FW_SIMM(w[k]));
            if (!nm || strcmp(nm, want[got]) != 0) break;
            got++;
        }
        if (got != 4 || !mode3) continue;
        *lo = f;
        *hi = f + 4u * (unsigned)k + 8; /* up to and including the call to exit() */
        hits++;
    }
    if (hits != 1) { *lo = *hi = 0; return -1; }
    return 0;
}

typedef struct {
    uintptr_t cmd_hid_proc_ext, cf_dict_get_val, cf_dict_get_data, cf_str_cmp, cf_str_get_cstr;
    FwTouch   touch;
    uintptr_t borrow_flag, borrow_ref, request_ui;
    /* optional: 0 / empty when not recognised */
    uintptr_t get_screen_mode, ap_session_start;
    FwLinkSites link;             /* callers of prop_set_int("persist.sys.link.type") */
} FwMenu;

/* Returns NULL when the menu can run, otherwise what is missing. need_touch=0: knob-only cars, which read
 * just the raw HID report and not the per-screen touch tables. */
static FW_UNUSED const char *fw_resolve_menu(FwMenu *s, int need_touch) {
#define FW_SYM(n) ((uintptr_t)dlsym(RTLD_DEFAULT, n))
    memset(s, 0, sizeof(*s));
    s->cmd_hid_proc_ext = FW_SYM("cmdHidMsgProcExt");
    if (!s->cmd_hid_proc_ext) return "cmdHidMsgProcExt";
    if (fw_resolve_touch(s->cmd_hid_proc_ext, &s->touch) != 0 && (need_touch || !s->touch.cfstr_hid_report)) {
        return "input handler data";
    }
    s->cf_dict_get_val  = FW_SYM("CFDictionaryGetValue");
    s->cf_dict_get_data = FW_SYM("CFDictionaryGetData");
    s->cf_str_cmp       = FW_SYM("CFStringCompare");
    s->cf_str_get_cstr  = FW_SYM("CFStringGetCString");
    if (!s->cf_dict_get_data || (need_touch && (!s->cf_dict_get_val || !s->cf_str_cmp || !s->cf_str_get_cstr))) {
        return "CoreFoundation functions";
    }
    s->borrow_flag = FW_SYM("screen_borrow_front_flag");
    s->borrow_ref  = FW_SYM("screen_borrow_count_ref");
    if (!s->borrow_flag || !s->borrow_ref) return "screen_borrow_*";
    s->request_ui  = FW_SYM("AirplayClientSendCmdRequestUI");
    if (need_touch && !s->request_ui) return "AirplayClientSendCmdRequestUI";

    s->ap_session_start = FW_SYM("AirPlayReceiverSessionStart");
    /* The replacement mirrors this function, so it is only used if the stock one still starts the same way */
    static const uint32_t gsm[4] = { 0x8c830000u, 0x24020001u, 0x14620007u, 0x24050003u };
    uintptr_t g = FW_SYM("_Z25getScreenModeFromInitModeP18AirPlayModeChanges");
    size_t gn = g ? fw_sym_size(g) : 0;
    if (gn >= 0x40 && gn <= 0xa0 && memcmp((const void *)g, gsm, sizeof(gsm)) == 0) s->get_screen_mode = g;
    /* the menu library exports msgProc itself, hence RTLD_NEXT */
    uintptr_t mp = (uintptr_t)dlsym(RTLD_NEXT, "_ZN16BtServicePrivate7msgProcEPKc");
    if (mp) (void)fw_resolve_link_sites(mp, &s->link);
    return NULL;
#undef FW_SYM
}

/* Range of FakeAutoImpl::stopAutoExtProcesss(), 0/0 if this pack does not export it */
static FW_UNUSED int fw_resolve_stop_auto(uintptr_t *lo, uintptr_t *hi) {
    *lo = (uintptr_t)dlsym(RTLD_DEFAULT, "_ZN12FakeAutoImpl19stopAutoExtProcesssEv");
    size_t n = *lo ? fw_sym_size(*lo) : 0;
    if (!n) *lo = 0;
    *hi = n ? *lo + n : 0;
    return n ? 0 : -1;
}

/* ---------- reading stock structures whose layout is not certain ---------- */

/*
 * Copy up to cap-1 bytes of a C string from an untrusted address without ever faulting:
 * each byte is probed through a pipe write (the kernel returns EFAULT instead of raising SIGSEGV).
 * Returns the length copied, or -1 if the first byte is unreadable.
 */
static FW_UNUSED int fw_safe_copy_cstr(const void *src, char *dst, size_t cap) {
    int pfd[2];
    if (!src || cap < 2 || pipe(pfd) != 0) return -1;
    size_t n = 0;
    int ok = 1;
    while (n + 1 < cap) {
        char c;
        if (write(pfd[1], (const char *)src + n, 1) != 1) { ok = (n > 0); break; }
        if (read(pfd[0], &c, 1) != 1) { ok = (n > 0); break; }
        if (c == '\0') break;
        dst[n++] = c;
    }
    dst[n] = '\0';
    close(pfd[0]);
    close(pfd[1]);
    return ok ? (int)n : -1;
}

static FW_UNUSED int fw_safe_copy_bytes(const void *src, void *dst, size_t n) {
    int pfd[2];
    if (!src || pipe(pfd) != 0) return -1;
    int ok = (n <= 64 && write(pfd[1], src, n) == (ssize_t)n && read(pfd[0], dst, n) == (ssize_t)n);
    close(pfd[0]);
    close(pfd[1]);
    return ok ? 0 : -1;
}

/* ---------- libsdvenc: x264 profile and encoder struct ---------- */

typedef struct {
    uint32_t *insn;               /* addiu a1, rX, %lo("high") */
    uint32_t  high, baseline;     /* instruction words before / after the patch */
} FwVenc;

/* The encoder struct layout the menu renderer relies on */
#define FW_VENC_X264_OFF  1260
#define FW_VENC_SPS_OFF   1264
#define FW_VENC_SPSL_OFF  1268
#define FW_VENC_PIC_OFF   864

static int fw_reads_field(uintptr_t fn, size_t size, uint32_t reg, int32_t off) {
    for (size_t k = 0; k < size / 4; k++) {
        uint32_t i = ((const uint32_t *)fn)[k];
        if (FW_OP(i) == 35 && (reg == 0 || FW_RS(i) == reg) && FW_RS(i) != 29 && FW_RS(i) != 28 && FW_SIMM(i) == off) return 1;
    }
    return 0;
}

static int fw_takes_field_addr(uintptr_t fn, size_t size, int32_t off) {
    for (size_t k = 0; k < size / 4; k++) {
        uint32_t i = ((const uint32_t *)fn)[k];
        if (FW_OP(i) == 9 && FW_RS(i) != 0 && FW_RS(i) != 29 && FW_SIMM(i) == off) return 1;
    }
    return 0;
}

static FW_UNUSED int fw_resolve_venc(uintptr_t new_fn, uintptr_t sps_fn, uintptr_t destroy_fn, uintptr_t encode_fn, FwVenc *v) {
    FwMod m;
    size_t size = fw_sym_size(new_fn), ssz = fw_sym_size(sps_fn), dsz = fw_sym_size(destroy_fn),
           esz = fw_sym_size(encode_fn);
    memset(v, 0, sizeof(*v));
    if (!size || !ssz || !dsz || !esz || fw_module(&m, (void *)new_fn) != 0) return -1;
    if (!fw_reads_field(sps_fn, ssz, 4, FW_VENC_SPS_OFF) || !fw_reads_field(sps_fn, ssz, 4, FW_VENC_SPSL_OFF) ||
        !fw_reads_field(destroy_fn, dsz, 0, FW_VENC_X264_OFF) || !fw_takes_field_addr(encode_fn, esz, FW_VENC_PIC_OFF)) return -2;
    /* the profile argument is set in the delay slot of (or just before) the call */
    for (size_t k = 0; k + 1 < size / 4; k++) {
        uint32_t *p = (uint32_t *)new_fn + k;
        if (FW_OP(*p) != 9 || FW_RT(*p) != 5 || FW_RS(*p) == 0 || FW_RS(*p) == 29) continue;
        for (const char *c = (const char *)m.rx_lo; (c = (const char *)memmem(c, (size_t)(m.rx_hi - (uintptr_t)c), "\0high", 6)) != NULL; c++) {
            uintptr_t hi = (uintptr_t)c + 1;
            if (FW_LO(hi - m.base) != (*p & 0xffffu)) continue;
            /* x264's profile names sit next to each other */
            uintptr_t from = hi > m.rx_lo + 64 ? hi - 64 : m.rx_lo;
            const char *b = (const char *)memmem((const void *)from, m.rx_hi - from < 128 ? m.rx_hi - from : 128, "\0baseline", 10);
            if (!b || FW_HI((uintptr_t)b + 1 - m.base) != FW_HI(hi - m.base)) continue;
            if (v->insn && v->insn != p) { memset(v, 0, sizeof(*v)); return -1; }
            v->insn = p;
            v->high = *p;
            v->baseline = (*p & 0xffff0000u) | FW_LO((uintptr_t)b + 1 - m.base);
        }
    }
    return v->insn ? 0 : -1;
}

/* ---------- sdsdk (stripped, fixed-address program) ---------- */

typedef struct {
    uintptr_t cod_insn;       /* li v0, 8  -> Class of Device "hands-free" */
    uintptr_t name_skip_insn; /* beqz: skips the remote name request when a name is cached */
    uintptr_t cancel_timer, at_cc, hfp_autoconn, connect_mac;
} FwSdsdk;

/* Next place at or after `from` that forms the full address of `str` with lui + addiu; 0 if none */
static uintptr_t fw_abs_ref(const FwMod *m, uintptr_t from, uintptr_t str) {
    for (uintptr_t a = from; a + 4 <= m->rx_hi; a += 4) {
        uint32_t i = *(const uint32_t *)a;
        if (FW_OP(i) != 9 || (i & 0xffffu) != FW_LO(str)) continue;
        for (int k = 1; k <= 64 && a - 4u * (unsigned)k >= m->rx_lo; k++) {
            uint32_t u = *(const uint32_t *)(a - 4u * (unsigned)k);
            if (FW_OP(u) == 15 && FW_RT(u) == FW_RS(i)) {
                if ((u & 0xffffu) == FW_HI(str)) return a;
                break;
            }
        }
    }
    return 0;
}

static int fw_calls_early(const FwMod *m, uintptr_t fn, uintptr_t callee, int within) {
    if (!fw_in_rx(m, fn, 4u * (unsigned)within) || (fn & 3) || !fw_is_frame(*(const uint32_t *)fn)) return 0;
    for (int k = 1; k < within; k++) {
        uint32_t i = ((const uint32_t *)fn)[k];
        if (fw_is_jal(i) && fw_jal_to(fn + 4u * (unsigned)k, i) == callee) return 1;
        if (fw_is_jr(i)) return 0;
    }
    return 0;
}

/* The function called within +/-`span` words of a reference to `str` that itself starts by calling `callee` */
static uintptr_t fw_called_near(const FwMod *m, const char *text, int span, uintptr_t callee) {
    uintptr_t hit = 0;
    for (const char *c = (const char *)m->rx_lo; (c = (const char *)memmem(c, (size_t)(m->rx_hi - (uintptr_t)c), text, strlen(text))) != NULL; c++) {
        uintptr_t str = (uintptr_t)c;
        while (str > m->rx_lo && *(const char *)(str - 1)) str--;
        if (str != (uintptr_t)c) continue;
        for (uintptr_t at = m->rx_lo; (at = fw_abs_ref(m, at, str)) != 0; at += 4) {
            for (int k = -span; k <= span; k++) {
                uintptr_t pc = at + (uintptr_t)(intptr_t)(k * 4);
                if (!fw_in_rx(m, pc, 4)) continue;
                uint32_t i = *(const uint32_t *)pc;
                if (!fw_is_jal(i)) continue;
                uintptr_t fn = fw_jal_to(pc, i);
                if (!fw_calls_early(m, fn, callee, 12)) continue;
                if (hit && hit != fn) return 0;
                hit = fn;
            }
        }
    }
    return hit;
}

static FW_UNUSED void fw_resolve_sdsdk(FwSdsdk *s) {
    FwMod m;
    memset(s, 0, sizeof(*s));
    if (fw_module(&m, NULL) != 0 || m.base != 0) return;

    int cod_n = 0, name_n = 0;
    for (uintptr_t a = m.rx_lo; a + 48 <= m.rx_hi; a += 4) {
        const uint32_t *w = (const uint32_t *)a;
        /* li v0,8 ; sb v0,X(sp) ; ... HCI Write_Class_of_Device (0x0c24) with 0x04, 0x24 as the next two bytes */
        if (w[0] == 0x24020008u && (w[1] & 0xffff0000u) == 0xa3a20000u) {
            int op = 0, b1 = 0, b2 = 0;
            for (int k = 2; k < 12; k++) {
                if (FW_OP(w[k]) == 9 && (w[k] & 0xffffu) == 0x0c24u) op = 1;
                if (w[k] == 0x24020004u) b1 = 1;
                if (w[k] == 0x24020024u) b2 = 1;
            }
            if (op && b1 && b2) { s->cod_insn = a; cod_n++; }
        }
        /* lb v0,0x18(sN) ; beqz v0,+N ; nop ; jal ; move a0,sN ; beqz v0 */
        if ((w[0] & 0xfc1fffffu) == 0x80020018u && (w[1] & 0xffff0000u) == 0x10400000u && (w[1] & 0xffffu) < 0x80u &&
            w[2] == 0 && fw_is_jal(w[3]) && w[4] == (0x00002025u | (FW_RS(w[0]) << 21)) && (w[5] & 0xffff0000u) == 0x10400000u) {
            s->name_skip_insn = a + 4;
            name_n++;
        }
    }
    if (cod_n != 1) s->cod_insn = 0;
    if (name_n != 1) s->name_skip_insn = 0;

    uintptr_t str = fw_find_str(&m, "delete auto conn timer", 0);
    uintptr_t at = str ? fw_abs_ref(&m, m.rx_lo, str) : 0;
    if (!at || fw_abs_ref(&m, at + 4, str)) return;
    for (int k = 0; k < 12 && !s->cancel_timer; k++) {
        if (fw_is_frame(*(const uint32_t *)(at - 4u * (unsigned)k))) s->cancel_timer = at - 4u * (unsigned)k;
    }
    if (!s->cancel_timer) return;
    s->at_cc = fw_called_near(&m, "AT#CC", 8, s->cancel_timer);
    s->connect_mac = fw_called_near(&m, "do_connect_device", 12, s->cancel_timer);
    if (s->at_cc == s->connect_mac) s->at_cc = s->connect_mac = 0;
    if (!s->at_cc) return;
    /* the AT#CC handler arms a timer with the auto-connect callback: the only code address it builds */
    const uint32_t *w = (const uint32_t *)s->at_cc;
    int n = 0;
    for (int k = 1; k < 64 && fw_in_rx(&m, s->at_cc + 4u * (unsigned)k, 4); k++) {
        if (fw_is_frame(w[k])) break;
        if (FW_OP(w[k]) != 9 || FW_RS(w[k]) == 0 || FW_RS(w[k]) == 29) continue;
        for (int j = k - 1; j > 0; j--) {
            if (fw_dest(w[j]) != (int)FW_RS(w[k])) continue;
            uintptr_t t = (w[j] << 16) + (uint32_t)FW_SIMM(w[k]);
            if (FW_OP(w[j]) == 15 && !(t & 3) && fw_in_rx(&m, t, 64) && fw_is_frame(*(const uint32_t *)t) && t != s->hfp_autoconn) {
                s->hfp_autoconn = t;
                n++;
            }
            break;
        }
    }
    if (n != 1) s->hfp_autoconn = 0;
}

#endif
