/* shared header: core/libs contract */
/* cleanup 2026-09-01 */
#ifndef LUC_H
#define LUC_H

#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>
#include <ctype.h>
#include <setjmp.h>
#include <time.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stddef.h>

#define LUC_VERSION   "LUC 0.2.0-beta-2"
#define LUC_MAXREG    200
#define LUC_MAXUPVAL  60
#define LUC_MAXCI     220
#define LUC_MAXSTACK  1000000
#define LUC_YIELDCODE (-1)

/* 1. values & objects */

typedef struct Obj      Obj;
typedef struct Str      Str;
typedef struct Table    Table;
typedef struct Proto    Proto;
typedef struct Closure  Closure;
typedef struct CFunc    CFunc;
typedef struct Buffer   Buffer;
typedef struct FileH    FileH;
typedef struct Socket   Socket;
typedef struct Upval    Upval;
typedef struct LucState LucState;

enum {
    LT_NIL=0, LT_BOOL, LT_NUM, LT_STR, LT_TABLE, LT_LIST, LT_FUNC,
    LT_CFUNC, LT_BUFFER, LT_CORO, LT_FILE, LT_PROTO, LT_UPVAL, LT_SOCKET
};

typedef struct {
    int t;
    union { double n; int b; Obj *o; } u;
} Value;

struct Obj { unsigned char type, marked; Obj *next; };

struct Str  { Obj o; Str *snext; int len; unsigned hash; char s[1]; };

typedef struct { Value k, v; } Entry;
struct Table {
    Obj o;
    Value *arr;  int alen, acap;      /* array part: 1..alen */
    Entry *ents; int ecap, ecount;    /* hash part: open addressing */
    unsigned tid, ver;               /* inline cache id + version */
    struct Table *meta;              /* metatable: __index/__call/... */
};

typedef struct { unsigned char instack; unsigned char idx; } UpvalDesc;
/* a local variable's name and where it lives, for error messages ("local 'x'") */
typedef struct LocVarInfo { Str *name; int reg, startpc, endpc; } LocVarInfo;

struct Proto {
    Obj o;
    uint32_t *code; int ncode, ccap;
    int      *lines;
    LocVarInfo *locv; int nlocv, locvcap;   /* debug names of locals */
    Str     **upnm;                         /* debug names of upvalues (nup) */
    int linedef;                            /* line where the function starts */
    Value    *k;    int nk, kcap;
    Proto   **p;    int np, pcap;
    UpvalDesc upvals[LUC_MAXUPVAL];
    int nparams, isvararg, maxstack, nup;
    Str *name, *source;
    int uses_karatsuba;   /* !karatsuba: exact big-int * here */
    int uses_strict;      /* !strict: no implicit globals, quoted dict keys */
    int vmopt;            /* superinstructions applied (see proto_fuse) */
    int jitid;            /* JIT cache slot + 1 (0 = not looked up yet) */
    int nojit;            /* JIT declined this proto: callers skip the JIT hook */
};

struct Upval {
    Obj o; LucState *L; int idx; int isclosed; Value closed; Upval *next;
};
#define UPVAL_PTR(u) ((u)->isclosed ? &(u)->closed : &(u)->L->stack[(u)->idx])

struct Closure { Obj o; Proto *p; int nup; Upval **up; };

typedef int (*CFn)(LucState *L,int base,int nargs,CFunc *self);
struct CFunc { Obj o; CFn fn; const char *name; int nup; Value *up; };

struct Buffer { Obj o; int len; unsigned char *b; };
struct FileH  { Obj o; FILE *f; int closed, isstd, ispipe; };
struct Socket { Obj o; intptr_t fd; int closed; unsigned char isserver; void *tlsctx;
                unsigned char isws; char *rbuf, *frag; size_t rlen, rcap, fraglen, fragcap; };

typedef struct CallInfo {
    Closure *cl;
    int func, base, nresults;
    uint32_t *savedpc;
} CallInfo;

enum { CO_START=0, CO_SUSPENDED, CO_RUNNING, CO_NORMAL, CO_DEAD };

struct LucState {
    Obj o;
    Value *stack; int stacksize, top;
    CallInfo *ci; int nci, cicap;
    Upval *openupv;
    int status;
    LucState *resumer;
    int yield_A, yield_C;      /* resume value slots */
    int yieldbase, nyield;     /* yielded values slot */
    int npending;              /* pre-pushed first-resume args */
    double waketime; int scheduled;
    Str *cursource; int curline;
};

extern Value NIL;

#define AS_STR(v)   ((Str*)(v).u.o)
#define AS_TAB(v)   ((Table*)(v).u.o)
#define AS_CL(v)    ((Closure*)(v).u.o)
#define AS_CF(v)    ((CFunc*)(v).u.o)
#define AS_BUF(v)   ((Buffer*)(v).u.o)
#define AS_CO(v)    ((LucState*)(v).u.o)
#define AS_FILE(v)  ((FileH*)(v).u.o)
#define AS_SOCK(v)  ((Socket*)(v).u.o)

/* 1b. opcodes + codecs (core/trans shared) */
enum {
    OP_MOVE, OP_LOADK, OP_LOADNIL, OP_LOADBOOL,
    OP_GETGLOBAL, OP_SETGLOBAL, OP_GETUPVAL, OP_SETUPVAL,
    OP_GETTABLE, OP_SETTABLE, OP_NEWTABLE, OP_SETLIST, OP_SELF,
    OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_POW,
    OP_UNM, OP_NOT, OP_LEN, OP_CONCAT,
    OP_EQ, OP_NE, OP_LT, OP_LE, OP_GT, OP_GE, OP_IN,
    OP_JMP, OP_JMPIF, OP_JMPIFNOT,
    OP_CALL, OP_RETURN, OP_CLOSURE, OP_VARARG, OP_CLOSE,
    OP_FORPREP, OP_FORLOOP, OP_TFORLOOP, OP_SLICE, OP_NEXT,
    OP_APPEND, OP_ADDEQ, OP_SUBEQ, OP_MULEQ, OP_DIVEQ,
    /* superinstructions: never emitted by the compiler; proto_fuse() rewrites a hot
       pair/triple in place at first interpretation (the following instructions stay
       untouched, so every jump target and every slow path is the original code) */
    OP_LOADKA,                 /* LOADK t,k ; ADD/SUB/MUL/DIV with t as an operand */
    OP_LOADKC,                 /* LOADK t,k ; EQ..GE with t ; JMPIFNOT on the result */
    OP_EQJ, OP_NEJ, OP_LTJ, OP_LEJ, OP_GTJ, OP_GEJ,   /* compare ; JMPIFNOT on it */
    OP_LOADKG,                 /* LOADK t,"name" ; GETTABLE r,obj,t   (obj.name) */
    OP_LOADKS,                 /* LOADK t,"name" ; SETTABLE obj,t,v   (obj.name = v) */
    OP_COUNT
};

#define I_ABC(o,a,b,c) (((uint32_t)(o)<<24)|(((uint32_t)(a)&0xFFu)<<16)|(((uint32_t)(b)&0xFFu)<<8)|((uint32_t)(c)&0xFFu))
#define I_ABx(o,a,bx)  (((uint32_t)(o)<<24)|(((uint32_t)(a)&0xFFu)<<16)|((uint32_t)(bx)&0xFFFFu))
#define I_AsBx(o,a,s)  I_ABx(o,a,(int)(s)+32767)

#define GET_OP(i)   ((int)((i)>>24))
#define GET_A(i)    ((int)(((i)>>16)&0xFFu))
#define GET_B(i)    ((int)(((i)>>8)&0xFFu))
#define GET_C(i)    ((int)((i)&0xFFu))
#define GET_Bx(i)   ((int)((i)&0xFFFFu))
#define GET_sBx(i)  (GET_Bx(i)-32767)

/* 2. global VM state (core) */

typedef struct ErrJmp { jmp_buf jb; struct ErrJmp *prev; } ErrJmp;
extern ErrJmp *luc_pcall_jb;   /* the handler pcall/xpcall set: errors it catches skip the costly report details */

typedef struct { LucState *co; double wake; } SchedEntry;

typedef struct LucV {
    Obj  *objects;
    Str **strtab; int strcap, nstr;
    size_t nalloc, gcthresh;
    int    gcoff;

    Table *globals;
    Table *stringlib, *listmeta, *bufferlib, *filelib;
    Table *listcore;         /* list core methods (shadow listmeta) */
    Table *tabmeta;          /* dict methods via dot access */
    Table *socklib;          /* socket methods (import net) */

    LucState *mainco, *cur;

    ErrJmp *errjmp;
    Value   errval;

    SchedEntry *sched; int nsched, schedcap;
    Table *loaded;           /* module cache for require() */
    unsigned tidcounter;     /* inline cache id */
} LucV;

extern LucV V;

/* yield machinery (core, for coro/task) */
typedef struct YieldPt { jmp_buf jb; struct YieldPt *prev; LucState *co; int cdepth; } YieldPt;
extern YieldPt *g_yp;
extern int    luc_argc;               /* main() argv, for os.args() */
extern char **luc_argv;

/* core funcs for libs */

/* platform (core) */
double luc_now(void);
void   luc_sleep(double s);
void  *lmalloc(size_t n);
void  *lrealloc(void *p,size_t n);
void  *lcalloc(size_t n);

/* values (inline helpers below) */
int truthy(Value v);
const char *type_name(Value v);

/* errors */
void luc_error(const char *fmt,...);
void luc_throw(Value err);
void luc_dg_user(const char *msg);                          /* error("...") from LUC code */
void luc_report_error(const char *msg,const char *context); /* the full, Rust-style report */
void luc_dg_add_source(const char *name,const char *src,int len);

/* strings */
Str *str_new(const char *s,int len);
Str *str_concat(Str *a,Str *b);          /* interned a..b, one copy */
int  luc_curline(LucState *L,Str **src);  /* line + source of the running instruction */
void num2str(double n,char *buf,size_t sz);
int  str2num(const char *s,int len,double *out);
Str *tostr(Value v);
extern const char *const HEXD;          /* hex digits (string+buffer) */
int  hexval(int c);                     /* hex digit to value */

static inline Value mknum(double d){ Value v; v.t=LT_NUM; v.u.n=d; return v; }
static inline Value mkbool(int b){ Value v; v.t=LT_BOOL; v.u.b=(b!=0); return v; }
static inline Value mkobj(int t,void*o){ Value v; v.t=t; v.u.o=(Obj*)o; return v; }
static inline Str *str_fromc(const char *s){ return str_new(s,(int)strlen(s)); }
static inline Value strv(const char *s,int n){ return mkobj(LT_STR,str_new(s,n)); }
static inline Value cstrv(const char *s){ return mkobj(LT_STR,str_fromc(s)); }

/* tables & lists */
Table *tab_new(int islist);
Value  tab_get(Table *t,Value k);
void   tab_set(Table *t,Value k,Value v);
int    tab_len(Table *t);
int    tab_next(Table *t,Value key,Value *ok,Value *ov);
void   list_push(Table *t,Value v);
void   list_insert(Table *t,int pos,Value v);
Value  list_removeat(Table *t,int pos);
int    val_rawequal(Value a,Value b);

/* object constructors */
Buffer   *buf_new(int n);
CFunc    *cfunc_new(CFn fn,const char *name,int nup);
FileH    *file_new(FILE *f,int isstd);
Socket   *sock_new(intptr_t fd,int isserver);
LucState *state_new(int stacksize);
void      ensure_stack(LucState *L,int need);

/* GC */
void gc_collect(void);

/* VM internals for libs */
int  vm_call(LucState *L,int func,int nargs,int nres);
int  vm_len(Value v);
int  vm_lessthan(Value a,Value b,int orequal);
int  vm_in(Value x,Value c);
void close_upvals(LucState *L,int level);
int  co_resume(LucState *co,Value *args,int nargs,Value *res,int *nres);
void sched_add(LucState *co,double wake);
void sched_remove(int i);
void sched_run(void);
void sched_poll(void);   /* run due tasks now, no sleep */

/* compiler + modules (require/import) */
Closure *luc_compile(const char *src,int len,const char *chunkname);
char *find_module(const char *name,int *len,char *found,size_t fcap);
char *find_system_module(const char *name,int *len,char *found,size_t fcap);
const char *luc_scriptdir(void);
int part_make_name(const char *path,char *out,size_t cap);
char *find_pack(const char *name,int *len,char *found,size_t fcap);

/* lib registration helpers (core) */
void   reg(Table *t,const char *name,CFn fn);
Table *newlib(const char *name);

/* arg-check helpers (core) */
double   checknum (LucState *L,int base,int nargs,int i,const char *fn);
int      checkint (LucState *L,int base,int nargs,int i,const char *fn);
Str     *checkstr (LucState *L,int base,int nargs,int i,const char *fn);
Table   *checktab (LucState *L,int base,int nargs,int i,const char *fn);
Buffer  *checkbuf (LucState *L,int base,int nargs,int i,const char *fn);
uint32_t checku32 (LucState *L,int base,int nargs,int i,const char *fn);

/* lib-side helpers */
int luc_try_bigmul(Value x,Value y,int force,Value *out);

#define LFN(name) static int name(LucState *L,int base,int nargs,CFunc *self)
#define UNUSED_SELF (void)self

static inline Value argv_(LucState *L,int base,int nargs,int i){
    return i<nargs? L->stack[base+i] : NIL;
}
#define AR(i) argv_(L,base,nargs,(i))
#define RET(i,v) do{ ensure_stack(L,base+(i)+2); L->stack[base+(i)]=(v); }while(0)

/* shared base<->table helper (base) */
int f_unpack(LucState *L,int base,int nargs,CFunc *self);

/* module entry points (one per lib) */

void  lucL_open_base(void);                 /* luc_lib_base.c   */
void  lucL_open_string(void);               /* luc_lib_string.c */
void  lucL_open_list(void);                 /* luc_lib_list.c   */
void  lucL_open_math(void);                 /* luc_lib_math.c   */
void  lucL_open_os(void);                   /* luc_lib_os.c     */
void  lucL_open_io(void);                   /* luc_lib_io.c     */
void  lucL_open_buffer(void);               /* luc_lib_buffer.c */
void  lucL_open_coro(void);                 /* luc_lib_coro.c   */
void  lucL_open_net(void);                  /* luc_lib_net.c    */
Value lucL_json_module(void);               /* luc_lib_json.c   (require)  */
Value lucL_window_module(void);             /* luc_lib_window.c (require)  */
Value lucL_net_module(LucState *L);         /* luc_lib_net.c    (import)   */
void  net_socket_close_fd(Socket *s);       /* luc_lib_net.c (GC fd cleanup) */

#endif /* LUC_H */
