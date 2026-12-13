/* LUC core: platform, values, GC, tables, lexer, parser, compiler, VM, modules, CLI */

/* 2026-09-01: added luc install */

#include "luc.h"
#define LUC_JIT_FALLBACK (-1)
int  luc_jit_run(Closure *cl);
int  luc_jit_call(LucState *L,int func,int nargs,int nres);
int  luc_aot_build(const char *src,int srclen,const char *outpath);
int  luc_aot_embedded(char **psrc,int *plen);
#if defined(_WIN32)
#  include <windows.h>
#  include <winhttp.h>
#  include <process.h>
#  include <conio.h>
#else
#  include <sys/wait.h>
#  include <termios.h>
#  include <sys/ioctl.h>
#  include <dirent.h>
#  include <sys/time.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

/* platform helpers */

double luc_now(void){
#if defined(_WIN32)
    static LARGE_INTEGER f; static int init=0; LARGE_INTEGER c;
    if(!init){ QueryPerformanceFrequency(&f); init=1; }
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart/(double)f.QuadPart;
#else
    struct timeval tv; gettimeofday(&tv,NULL);
    return (double)tv.tv_sec + (double)tv.tv_usec*1e-6;
#endif
}
void luc_sleep(double s){
    if(s<=0) return;
#if defined(_WIN32)
    Sleep((DWORD)(s*1000.0));
#else
    struct timespec ts;
    ts.tv_sec  = (time_t)s;
    ts.tv_nsec = (long)((s-(double)ts.tv_sec)*1e9);
    nanosleep(&ts,NULL);
#endif
}

void *lmalloc(size_t n){
    void *p = malloc(n?n:1);
    if(!p){ fprintf(stderr,"luc: out of memory\n"); exit(1); }
    return p;
}
void *lrealloc(void *p,size_t n){
    void *q = realloc(p,n?n:1);
    if(!q){ fprintf(stderr,"luc: out of memory\n"); exit(1); }
    return q;
}
void *lcalloc(size_t n){ void*p=lmalloc(n); memset(p,0,n); return p; }

Value NIL = { LT_NIL, {0} };
LucV V;                     /* global VM state (extern in luc.h) */

int truthy(Value v){ return !(v.t==LT_NIL || (v.t==LT_BOOL && !v.u.b)); }

/* errors, allocation, strings, constructors */

/* ---- error reports (part 1: what went wrong, collected when the error is raised) ----
   The error value stays the plain "file:line: message" string (pcall sees exactly that).
   Next to it g_dg keeps the details a person needs: the exact column, what to underline,
   a second place to point at, help lines and the call stack. luc_report_error() prints
   them when nothing caught the error. */
#define DG_MAXFR 24
typedef struct { char src[300]; int line, col, len; char label[240]; } DgSpan;
static struct {
    int on;                      /* describes the error whose text is msg */
    char msg[1200];
    char kind[20];               /* syntax, name, type, index, call, argument, raised, runtime */
    char head[600];              /* short headline (msg without "file:line: ") */
    DgSpan main, second; int has2;
    char find[128]; int findmode;   /* runtime: word to underline (1 = name before '(' / ':') */
    char help[4][400]; int nhelp;
    char note[3][400]; int nnote;
    int nfr; struct { char src[300]; int line; char fn[100]; int rep; } fr[DG_MAXFR]; int frmore;
} g_dg;

ErrJmp *luc_pcall_jb;
static int dg_quiet(void){ return V.errjmp&&V.errjmp==luc_pcall_jb; }
static void dg_begin(const char *msg,const char *kind){
    memset(&g_dg,0,sizeof g_dg);
    g_dg.on=1;
    snprintf(g_dg.msg,sizeof g_dg.msg,"%s",msg);
    snprintf(g_dg.kind,sizeof g_dg.kind,"%s",kind);
}
static void dg_help(const char *fmt,...){
    va_list ap; if(g_dg.nhelp>=4) return;
    va_start(ap,fmt); vsnprintf(g_dg.help[g_dg.nhelp++],sizeof g_dg.help[0],fmt,ap); va_end(ap);
}
static void dg_note(const char *fmt,...){
    va_list ap; if(g_dg.nnote>=3) return;
    va_start(ap,fmt); vsnprintf(g_dg.note[g_dg.nnote++],sizeof g_dg.note[0],fmt,ap); va_end(ap);
}
static void dg_set(DgSpan *sp,const char *src,int line,int col,int len,const char *label){
    snprintf(sp->src,sizeof sp->src,"%s",src?src:"?");
    sp->line=line; sp->col=col; sp->len=len;
    snprintf(sp->label,sizeof sp->label,"%s",label?label:"");
}
/* edit distance, ignoring case; small strings only */
static int dg_dist(const char *a,const char *b){
    int la=(int)strlen(a), lb=(int)strlen(b), d[40][40];
    if(la>38||lb>38) return 99;
    for(int i=0;i<=la;i++) d[i][0]=i;
    for(int j=0;j<=lb;j++) d[0][j]=j;
    for(int i=1;i<=la;i++) for(int j=1;j<=lb;j++){
        int c=tolower((unsigned char)a[i-1])!=tolower((unsigned char)b[j-1]);
        int v=d[i-1][j]+1; if(d[i][j-1]+1<v) v=d[i][j-1]+1; if(d[i-1][j-1]+c<v) v=d[i-1][j-1]+c;
        if(i>1&&j>1&&tolower((unsigned char)a[i-1])==tolower((unsigned char)b[j-2])&&
           tolower((unsigned char)a[i-2])==tolower((unsigned char)b[j-1])&&d[i-2][j-2]+1<v) v=d[i-2][j-2]+1;
        d[i][j]=v;
    }
    return d[la][lb];
}
static int dg_close(const char *want,const char *have){
    int n=(int)strlen(want), lim=n<=3?1:n<=6?2:3, dd;
    if(!strcmp(want,have)) return 0;
    dd=dg_dist(want,have);
    if(dd<=lim) return 1;
    return 0;
}
/* best-matching names: keeps up to 3 */
typedef struct { char name[3][80]; int dist[3]; int n; } DgSugg;
static void dg_offer(DgSugg *s,const char *want,const char *have){
    int dd,i,j;
    if(!have||!*have||!strcmp(want,have)||(have[0]=='_'&&have[1]=='_')) return;
    if(!dg_close(want,have)) return;
    dd=dg_dist(want,have);
    for(i=0;i<s->n;i++) if(!strcmp(s->name[i],have)) return;
    for(i=0;i<s->n&&s->dist[i]<=dd;i++);
    if(i>=3) return;
    for(j=(s->n<3?s->n:2);j>i;j--){ memcpy(s->name[j],s->name[j-1],80); s->dist[j]=s->dist[j-1]; }
    snprintf(s->name[i],80,"%s",have); s->dist[i]=dd;
    if(s->n<3) s->n++;
}
static void dg_offer_table(DgSugg *s,const char *want,Table *t,int depth){
    if(!t||depth>3) return;
    for(int i=0;i<t->ecap;i++)
        if(t->ents[i].k.t==LT_STR&&t->ents[i].v.t!=LT_NIL) dg_offer(s,want,AS_STR(t->ents[i].k)->s);
    if(t->meta){
        for(int i=0;i<t->meta->ecap;i++)
            if(t->meta->ents[i].k.t==LT_STR&&!strcmp(AS_STR(t->meta->ents[i].k)->s,"__index")&&
               (t->meta->ents[i].v.t==LT_TABLE||t->meta->ents[i].v.t==LT_LIST))
                dg_offer_table(s,want,AS_TAB(t->meta->ents[i].v),depth+1);
    }
}
/* the keys a table answers to (its own and its __index chain), as "a, b, c" */
static int dg_keys(Table *t,char *out,size_t cap,int depth){
    int n=0; size_t o=strlen(out);
    if(!t||depth>3) return 0;
    for(int i=0;i<t->ecap&&o+40<cap;i++)
        if(t->ents[i].k.t==LT_STR&&t->ents[i].v.t!=LT_NIL){
            const char *k=AS_STR(t->ents[i].k)->s;
            if(k[0]=='_'&&k[1]=='_') continue;
            o+=(size_t)snprintf(out+o,cap-o,"%s%s",o?", ":"",k); n++;
        }
    if(t->meta)
        for(int i=0;i<t->meta->ecap;i++)
            if(t->meta->ents[i].k.t==LT_STR&&!strcmp(AS_STR(t->meta->ents[i].k)->s,"__index")&&
               (t->meta->ents[i].v.t==LT_TABLE||t->meta->ents[i].v.t==LT_LIST))
                n+=dg_keys(AS_TAB(t->meta->ents[i].v),out,cap,depth+1);
    return n;
}

/* which instruction last wrote register reg before lastpc (-1: unknown / more than one path) */
static int dg_jumpop(int op){ return op==OP_JMP||op==OP_JMPIF||op==OP_JMPIFNOT||op==OP_FORPREP||op==OP_FORLOOP; }
static int dg_setreg(Proto *p,int lastpc,int reg){
    int setreg=-1, jmptarget=0;
    if(lastpc>p->ncode) lastpc=p->ncode;
    for(int pc=0;pc<lastpc;pc++){
        uint32_t i=p->code[pc]; int op=GET_OP(i), a=GET_A(i), change=0;
        if(dg_jumpop(op)){
            int dest=pc+1+GET_sBx(i);
            if(pc<dest&&dest<=lastpc&&dest>jmptarget) jmptarget=dest;
            if(op==OP_FORPREP||op==OP_FORLOOP) change=reg>=a;
        } else switch(op){
            case OP_SETGLOBAL: case OP_SETUPVAL: case OP_SETTABLE: case OP_SETLIST:
            case OP_RETURN: case OP_CLOSE: case OP_APPEND: break;
            case OP_LOADNIL: change=reg>=a&&reg<=a+GET_B(i); break;
            case OP_SELF: change=reg==a||reg==a+1; break;
            case OP_MOVE: case OP_LOADK: case OP_LOADKA: case OP_LOADKC: case OP_LOADKG:
            case OP_LOADKS: case OP_LOADBOOL: case OP_GETGLOBAL: case OP_GETUPVAL:
            case OP_GETTABLE: case OP_NEWTABLE: case OP_ADD: case OP_SUB: case OP_MUL:
            case OP_DIV: case OP_MOD: case OP_POW: case OP_UNM: case OP_NOT: case OP_LEN:
            case OP_CONCAT: case OP_EQ: case OP_NE: case OP_LT: case OP_LE: case OP_GT:
            case OP_GE: case OP_IN: case OP_EQJ: case OP_NEJ: case OP_LTJ: case OP_LEJ:
            case OP_GTJ: case OP_GEJ: case OP_CLOSURE:
                change=reg==a; break;
            default: change=reg>=a; break;        /* CALL, VARARG, loops, anything new */
        }
        if(change) setreg=pc<jmptarget?-1:pc;
    }
    return setreg;
}
static int dg_isloadk(int op){ return op==OP_LOADK||op==OP_LOADKA||op==OP_LOADKC||op==OP_LOADKG||op==OP_LOADKS; }
static const char *dg_kname(Proto *p,int pc,int reg){
    int sp=dg_setreg(p,pc,reg);
    if(sp>=0&&dg_isloadk(GET_OP(p->code[sp]))){
        int k=GET_Bx(p->code[sp]);
        if(k<p->nk&&p->k[k].t==LT_STR) return AS_STR(p->k[k])->s;
    }
    return NULL;
}
static const char *dg_localname(Proto *p,int pc,int reg){
    const char *r=NULL;
    for(int i=0;i<p->nlocv;i++)
        if(p->locv[i].reg==reg&&p->locv[i].startpc<=pc&&(p->locv[i].endpc<0||pc<p->locv[i].endpc)) r=p->locv[i].name->s;
    if(r&&r[0]=='_'&&r[1]=='_') return NULL;
    return r;
}
/* "global 'x'" / "local 'x'" / "field 'x'" / "method 'x'": kind + name of what is in reg at pc */
static int dg_objname(Proto *p,int pc,int reg,const char **kind,const char **name,int depth){
    const char *ln=dg_localname(p,pc,reg);
    int sp;
    if(ln){ *kind="local"; *name=ln; return 1; }
    if(depth>4) return 0;
    sp=dg_setreg(p,pc,reg);
    if(sp<0) return 0;
    {   uint32_t i=p->code[sp]; int op=GET_OP(i);
        if(op==OP_MOVE&&GET_B(i)<GET_A(i)) return dg_objname(p,sp,GET_B(i),kind,name,depth+1);
        if(op==OP_GETGLOBAL){
            int k=GET_Bx(i); if(k<p->nk&&p->k[k].t==LT_STR){ *kind="global"; *name=AS_STR(p->k[k])->s; return 1; }
        }
        if(op==OP_GETTABLE){ const char *k=dg_kname(p,sp,GET_C(i)); if(k){ *kind="field"; *name=k; return 1; } }
        if(op==OP_SELF){ const char *k=dg_kname(p,sp,GET_C(i)); if(k){ *kind="method"; *name=k; return 1; } }
        if(op==OP_GETUPVAL&&p->upnm&&GET_B(i)<p->nup&&p->upnm[GET_B(i)]){
            *kind="variable"; *name=p->upnm[GET_B(i)]->s; return 1;
        }
    }
    return 0;
}

/* the running LUC function's proto, the faulting instruction and its frame base */
static int dg_where(LucState *L,Proto **pp,int *pc,Value **base){
    CallInfo *ci;
    if(!L||L->nci<=0) return 0;
    ci=&L->ci[L->nci-1];
    if(!ci->cl||!ci->cl->p||!ci->savedpc) return 0;
    *pp=ci->cl->p; *pc=(int)(ci->savedpc-ci->cl->p->code)-1;
    if(*pc<0||*pc>=(*pp)->ncode) return 0;
    *base=L->stack+ci->base;
    return 1;
}
static void dg_frames(LucState *L){
    int n=0;
    if(!L) return;
    for(int k=L->nci-1;k>=0;k--){
        CallInfo *ci=&L->ci[k];
        Proto *p; int pc;
        if(!ci->cl||!ci->cl->p||!ci->savedpc) continue;
        p=ci->cl->p; pc=(int)(ci->savedpc-p->code)-1;
        if(pc<0) pc=0;
        if(pc>=p->ncode) pc=p->ncode-1;
        if(n>0&&g_dg.fr[n-1].line==(p->ncode>0?p->lines[pc]:0)&&p->source&&!strcmp(g_dg.fr[n-1].src,p->source->s)){
            g_dg.fr[n-1].rep++; continue;                  /* the same call again (recursion) */
        }
        if(n>=DG_MAXFR){ g_dg.frmore++; continue; }
        snprintf(g_dg.fr[n].src,sizeof g_dg.fr[n].src,"%s",p->source?p->source->s:"?");
        g_dg.fr[n].line=p->ncode>0?p->lines[pc]:0; g_dg.fr[n].rep=0;
        if(p->name&&strcmp(p->name->s,"?"))
            snprintf(g_dg.fr[n].fn,sizeof g_dg.fr[n].fn,"%s",p->name->s);
        else if(k==0&&L==V.mainco) snprintf(g_dg.fr[n].fn,sizeof g_dg.fr[n].fn,"<main file>");
        else snprintf(g_dg.fr[n].fn,sizeof g_dg.fr[n].fn,"<function from line %d>",p->linedef);
        n++;
    }
    g_dg.nfr=n;
}

/* the source of every chunk compiled, for the code snippet in a report */
static struct { char *name; char *src; int len; } g_srcreg[96];
static int g_srcnext;
void luc_dg_add_source(const char *name,const char *src,int len){
    int slot=-1;
    if(!name||!src||len<0) return;
    for(int i=0;i<96;i++) if(g_srcreg[i].name&&!strcmp(g_srcreg[i].name,name)){ slot=i; break; }
    if(slot<0){ slot=g_srcnext; g_srcnext=(g_srcnext+1)%96; free(g_srcreg[slot].name); g_srcreg[slot].name=NULL; }
    free(g_srcreg[slot].src);
    if(!g_srcreg[slot].name){
        size_t n=strlen(name); g_srcreg[slot].name=(char*)malloc(n+1);
        if(!g_srcreg[slot].name) return;
        memcpy(g_srcreg[slot].name,name,n+1);
    }
    g_srcreg[slot].src=(char*)malloc((size_t)len+1);
    if(!g_srcreg[slot].src){ g_srcreg[slot].len=0; return; }
    memcpy(g_srcreg[slot].src,src,(size_t)len); g_srcreg[slot].src[len]=0;
    g_srcreg[slot].len=len;
}
static const char *dg_source(const char *name,int *len){
    for(int i=0;i<96;i++) if(g_srcreg[i].name&&g_srcreg[i].src&&!strcmp(g_srcreg[i].name,name)){
        *len=g_srcreg[i].len; return g_srcreg[i].src;
    }
    return NULL;
}
/* line n (1-based) of text: pointer + length without the line break */
static const char *dg_line(const char *s,int len,int n,int *ll){
    const char *p=s, *e=s+len;
    for(int i=1;i<n&&p<e;i++){ const char *q=memchr(p,'\n',(size_t)(e-p)); if(!q) return NULL; p=q+1; }
    if(p>e) return NULL;
    { const char *q=memchr(p,'\n',(size_t)(e-p)); int l=(int)((q?q:e)-p);
      if(l>0&&p[l-1]=='\r') l--;
      *ll=l; }
    return p;
}
/* where `name` is created in a chunk: "create function name", "create name", "function name" */
static int dg_defined_at(const char *src,int len,const char *name){
    int ln=1, nl=(int)strlen(name);
    const char *p=src, *e=src+len;
    while(p<e){
        const char *q=memchr(p,'\n',(size_t)(e-p)), *le=q?q:e, *t=p;
        while(t<le&&(*t==' '||*t=='\t')) t++;
        if(le-t>7&&!strncmp(t,"create ",7)){
            t+=7; while(t<le&&*t==' ') t++;
            if(le-t>9&&!strncmp(t,"function ",9)){ t+=9; while(t<le&&*t==' ') t++; }
        } else if(le-t>9&&(!strncmp(t,"function ",9))){ t+=9; while(t<le&&*t==' ') t++; }
        else if(le-t>8&&(!strncmp(t,"command ",8))){ t+=8; while(t<le&&*t==' ') t++; }
        else t=NULL;
        if(t&&le-t>=nl&&!strncmp(t,name,(size_t)nl)&&(t+nl==le||!(isalnum((unsigned char)t[nl])||t[nl]=='_')))
            return ln;
        if(!q) break;
        p=q+1; ln++;
    }
    return 0;
}

/* runtime error: fill g_dg from the faulting instruction; may add " (global 'x')" to msg */
static void dg_runtime(char *msg,size_t cap,const char *bare){
    LucState *L=V.cur; Proto *p=NULL; int pc=0; Value *base=NULL;
    const char *kind=NULL,*name=NULL, *srcname, *owner=NULL;
    int reg=-1, have=0, op=-1, line=0;
    char extra[200]=""; const char *kd="runtime";
    if(!strncmp(bare,"attempt to call",15)) kd="call";
    else if(!strncmp(bare,"attempt to index",16)||!strncmp(bare,"list index",10)||!strncmp(bare,"table index",11)) kd="index";
    else if(!strncmp(bare,"attempt to perform",18)||!strncmp(bare,"attempt to concatenate",22)||
            !strncmp(bare,"attempt to compare",18)||!strncmp(bare,"attempt to get length",21)||
            !strncmp(bare,"attempt to use 'in'",19)) kd="type";
    else if(!strncmp(bare,"bad argument",12)) kd="argument";
    else if(strstr(bare,"stack overflow")) kd="overflow";
    else if(strstr(bare,"is Lua syntax")) kd="lua";
    if(dg_where(L,&p,&pc,&base)){
        uint32_t ins=p->code[pc]; op=GET_OP(ins);
        line=p->lines[pc];
        /* a fused LOADK* runs the next instruction too: the fault is there */
        if(dg_isloadk(op)&&op!=OP_LOADK&&pc+1<p->ncode){ pc++; ins=p->code[pc]; op=GET_OP(ins); }
        if(!strcmp(kd,"call")&&op==OP_CALL) reg=GET_A(ins);
        else if(!strcmp(kd,"index")&&(op==OP_GETTABLE||op==OP_SELF)) reg=GET_B(ins);
        else if(!strcmp(kd,"index")&&op==OP_SETTABLE) reg=GET_A(ins);
        else if(!strcmp(kd,"type")){
            int b=GET_B(ins), c=GET_C(ins);
            const char *bad=strstr(bare," a ");          /* "... on a nil value" */
            if(op==OP_LEN||op==OP_UNM) reg=b;
            else if((op>=OP_ADD&&op<=OP_IN)||(op>=OP_EQJ&&op<=OP_GEJ)){
                if(bad){ char tn[24]; int k=0; bad+=3; while(bad[k]&&bad[k]!=' '&&k<23){ tn[k]=bad[k]; k++; } tn[k]=0;
                    if(base&&!strcmp(type_name(base[b]),tn)) reg=b;
                    else if(base&&!strcmp(type_name(base[c]),tn)) reg=c;
                    else reg=b;
                } else reg=b;
            }
        } else if(!strcmp(kd,"argument")&&op==OP_CALL) reg=GET_A(ins);
        if(!strcmp(kd,"type")&&op>=OP_ADDEQ&&op<=OP_DIVEQ&&base){
            /* obj[key] += v : either v or the field itself is the bad one */
            int b=GET_B(ins), c=GET_C(ins); const char *bad=strstr(bare," a "); char tn[24]="";
            if(bad){ int k=0; bad+=3; while(bad[k]&&bad[k]!=' '&&k<23){ tn[k]=bad[k]; k++; } tn[k]=0; }
            if(tn[0]&&!strcmp(type_name(base[c]),tn)) reg=c;
            else { const char *kn=dg_kname(p,pc,b); if(kn){ const char *k2,*n2; kind="field"; name=kn; have=1;
                   if(dg_objname(p,pc,GET_A(ins),&k2,&n2,1)) owner=n2; } }
        }
        if(reg>=0) have=dg_objname(p,pc,reg,&kind,&name,0);
        if(have&&reg>=0&&!strcmp(kind,"field")){        /* p.bonus: owner = p */
            int sp=dg_setreg(p,pc,reg); const char *k2,*n2;
            if(sp>=0&&GET_OP(p->code[sp])==OP_GETTABLE&&dg_objname(p,sp,GET_B(p->code[sp]),&k2,&n2,1)) owner=n2;
        }
    }
    srcname=(p&&p->source)?p->source->s:"?";
    if(!p){ Str *cs=NULL; int cl=L?luc_curline(L,&cs):0; if(cs){ srcname=cs->s; line=cl; } }
    if(have&&(!strcmp(kd,"call")||!strcmp(kd,"index")||!strcmp(kd,"type"))&&!strstr(bare,"(")){
        snprintf(extra,sizeof extra," (%s '%s')",kind,name);
        if(strlen(msg)+strlen(extra)<cap) strcat(msg,extra);
    }
    dg_begin(msg,kd);
    snprintf(g_dg.head,sizeof g_dg.head,"%s%s",bare,extra);
    dg_set(&g_dg.main,srcname,line,0,0,"");
    if(have){ snprintf(g_dg.find,sizeof g_dg.find,"%s",name); g_dg.findmode=!strcmp(kd,"call")?1:0; }
    if(dg_quiet()) return;               /* pcall will catch it: the name above is enough */
    dg_frames(L);

    /* what to say under the code, and what to try */
    {   const char *src=NULL; int slen=0; int defl=0;
        if(p&&p->source) src=dg_source(p->source->s,&slen);
        if(!strcmp(kd,"call")){
            const char *tn=strstr(bare,"a ")?strstr(bare,"a ")+2:"nil value";
            int isnil=!strncmp(tn,"nil",3);
            if(have){
                snprintf(g_dg.main.label,sizeof g_dg.main.label,"`%s` is %s here, so it cannot be called",name,isnil?"nil":tn);
                if(isnil){
                    DgSugg sg; memset(&sg,0,sizeof sg);
                    if(!strcmp(kind,"global")||!strcmp(kind,"local")||!strcmp(kind,"variable")){
                        if(src) defl=dg_defined_at(src,slen,name);
                        for(int i=0;i<V.globals->ecap;i++)
                            if(V.globals->ents[i].k.t==LT_STR&&V.globals->ents[i].v.t!=LT_NIL)
                                dg_offer(&sg,name,AS_STR(V.globals->ents[i].k)->s);
                        for(int i=0;i<p->nlocv;i++)
                            if(p->locv[i].startpc<=pc&&(p->locv[i].endpc<0||pc<p->locv[i].endpc)) dg_offer(&sg,name,p->locv[i].name->s);
                        if(p->upnm) for(int i=0;i<p->nup;i++) if(p->upnm[i]) dg_offer(&sg,name,p->upnm[i]->s);
                        if(defl>line) dg_help("`%s` is created on line %d, below this line. LUC runs from the top, so move it above line %d, or call it as connect(function.%s()) to wait for it",name,defl,line,name);
                        else if(defl>0&&defl<line) dg_help("`%s` is created on line %d, but inside another block or function, so it is not visible here (or it was set back to nil)",name,defl);
                        if(sg.n) dg_help("did you mean `%s`?%s%s%s%s",sg.name[0],sg.n>1?" (or `":"",sg.n>1?sg.name[1]:"",sg.n>1?"`":"",sg.n>1?")":"");
                        if(!defl&&!sg.n) dg_note("nothing named `%s` exists when this line runs - create it first: create function %s() ... end",name,name);
                    } else {   /* field / method */
                        Value obj=NIL;
                        uint32_t si; int sp=dg_setreg(p,pc,reg);
                        if(sp>=0){ si=p->code[sp];
                            if(GET_OP(si)==OP_SELF) obj=base[GET_A(si)+1];
                            else if(GET_OP(si)==OP_GETTABLE&&GET_B(si)!=GET_A(si)) obj=base[GET_B(si)];
                        }
                        if(obj.t==LT_TABLE||obj.t==LT_LIST){
                            char keys[300]=""; int nk;
                            dg_offer_table(&sg,name,AS_TAB(obj),0);
                            if(sg.n) dg_help("did you mean `%s`?",sg.name[0]);
                            nk=dg_keys(AS_TAB(obj),keys,sizeof keys,0);
                            if(nk>0&&nk<=14) dg_note("that %s has: %s",obj.t==LT_LIST?"list":"table",keys);
                        }
                        if(!sg.n) dg_note("there is no %s called `%s` on it - check the spelling, or that the library that adds it is imported",!strcmp(kind,"method")?"method":"function",name);
                    }
                } else dg_help("only functions can be called; `%s` holds a %s",name,tn);
            } else snprintf(g_dg.main.label,sizeof g_dg.main.label,"this value is %s, so it cannot be called",isnil?"nil":tn);
        } else if(!strcmp(kd,"index")){
            if(!strncmp(bare,"attempt to index",16)){
                const char *tn=strstr(bare," a ")?strstr(bare," a ")+3:"nil value";
                if(have){
                    snprintf(g_dg.main.label,sizeof g_dg.main.label,"`%s` is %s here, so it has no fields",name,!strncmp(tn,"nil",3)?"nil":tn);
                    if(!strncmp(tn,"nil",3)){
                        dg_help("check it before using it: if %s != nil then ... end",name);
                        if(!strcmp(kind,"field")) dg_note("`%s` does not exist on the table it was read from (or was never set)",name);
                        else if(!strcmp(kind,"global")&&src&&(defl=dg_defined_at(src,slen,name))>line)
                            dg_help("`%s` is created on line %d, below this line",name,defl);
                    }
                } else snprintf(g_dg.main.label,sizeof g_dg.main.label,"this value is %s, so it has no fields",!strncmp(tn,"nil",3)?"nil":tn);
            } else if(strstr(bare,"out of range")){
                snprintf(g_dg.main.label,sizeof g_dg.main.label,"this index is outside the list");
                dg_note("lists start at 0: a list with 3 items has indexes 0, 1 and 2 - len(list) gives the count");
            } else if(strstr(bare,"not an integer")){
                snprintf(g_dg.main.label,sizeof g_dg.main.label,"list indexes are whole numbers");
                dg_help("round it first: list[math.floor(i)]");
            } else if(strstr(bare,"index is nil")){
                snprintf(g_dg.main.label,sizeof g_dg.main.label,"the key used here is nil");
                dg_help("a dict key cannot be nil - check the variable used as the key");
            }
        } else if(!strcmp(kd,"type")){
            const char *tn=strstr(bare," a ")?strstr(bare," a ")+3:"";
            char t1[24]="";
            { int k=0; while(tn[k]&&tn[k]!=' '&&k<23){ t1[k]=tn[k]; k++; } t1[k]=0; }
            if(have) snprintf(g_dg.main.label,sizeof g_dg.main.label,"`%s` is %s here",name,t1[0]?t1:"the wrong type");
            else snprintf(g_dg.main.label,sizeof g_dg.main.label,"%s value used here",t1[0]?t1:"wrong");
            if(!strncmp(bare,"attempt to perform",18)){
                if(!strcmp(t1,"nil")){
                    if(have&&!strcmp(kind,"field")) dg_help("`%s.%s` is not set: set it first, or use a default: (%s.%s or 0)",owner?owner:"x",name,owner?owner:"x",name);
                    else if(have&&!strcmp(kind,"global")) dg_help("`%s` has no value: create it first, e.g. create %s = 0",name,name);
                    else if(have) dg_help("give `%s` a value first, e.g. %s = 0",name,name);
                    else dg_help("one side of the math is nil - check that every variable has a value");
                } else if(!strcmp(t1,"string")){
                    dg_help("to join text use +#  (\"score: \" +# n)");
                    dg_help("to read a number from text use tonumber(s)");
                } else dg_note("math works on numbers; this is a %s",t1);
            } else if(!strncmp(bare,"attempt to concatenate",22)){
                if(have) dg_help("+# needs text or numbers: use tostring(%s), or (%s or \"\") for a default",name,name);
                else dg_help("+# needs text or numbers: wrap the value in tostring(...)");
            } else if(!strncmp(bare,"attempt to compare",18)){
                dg_help("both sides of < > <= >= must be numbers (or both text): convert with tonumber(...) or tostring(...)");
            } else if(!strncmp(bare,"attempt to get length",21)){
                dg_help("len() works on text, lists and dicts");
            }
        } else if(!strcmp(kd,"argument")){
            if(have) snprintf(g_dg.main.label,sizeof g_dg.main.label,"wrong value given to `%s`",name);
            else snprintf(g_dg.main.label,sizeof g_dg.main.label,"wrong value given here");
            {   const char *lib=NULL;
                if(have&&!strcmp(kind,"field")){            /* string.upper -> help string */
                    int sp=dg_setreg(p,pc,reg); const char *k2,*n2;
                    if(sp>=0&&GET_OP(p->code[sp])==OP_GETTABLE&&dg_objname(p,sp,GET_B(p->code[sp]),&k2,&n2,1)&&!strcmp(k2,"global")) lib=n2;
                }
                if(lib) dg_note("see `luc help %s` for how to call %s.%s",lib,lib,name);
                else { const char *q=strchr(bare,'\''); if(q){ char fn[64]; int k=0; q++; while(q[k]&&q[k]!='\''&&k<63){ fn[k]=q[k]; k++; } fn[k]=0;
                    char *dot=strchr(fn,'.'); if(dot) *dot=0;
                    dg_note("see `luc help %s` for how to call it",fn); } } }
        } else if(!strncmp(bare,"module '",8)&&strstr(bare,"not found")){
            char mod[80]; int k=0; const char *q=bare+8; while(q[k]&&q[k]!='\''&&k<79){ mod[k]=q[k]; k++; } mod[k]=0;
            snprintf(g_dg.main.label,sizeof g_dg.main.label,"nothing named '%s' to import",mod);
            if(strstr(bare,"luc install")) ;
            else if(!strcmp(mod,"discord")||!strcmp(mod,"ai")||!strcmp(mod,"window"))
                dg_help("it is a LUC package: install it with  luc install -p %s",mod);
            else dg_help("LUC looks for %s.luc next to this file and in luc_modules - check the name and the folder",mod);
        } else if(!strcmp(kd,"overflow")){
            snprintf(g_dg.main.label,sizeof g_dg.main.label,"the calls never stopped here");
            dg_help("a function keeps calling itself: give it a case that returns without calling again");
        } else if(!strcmp(kd,"lua")){
            const char *d=strstr(bare," - ");
            if(d){ dg_help("%s",d+3); snprintf(g_dg.head,sizeof g_dg.head,"%.*s",(int)(d-bare),bare); }
        }
    }
}

void luc_throw(Value err){
    V.errval = err;
    if(V.errjmp) longjmp(V.errjmp->jb,1);
    fprintf(stderr,"luc: unprotected error: %s\n",
            err.t==LT_STR?AS_STR(err)->s:type_name(err));
    exit(1);
}

void luc_error(const char *fmt,...){
    char buf[1024]; char msg[1200]; va_list ap;
    va_start(ap,fmt); vsnprintf(buf,sizeof buf,fmt,ap); va_end(ap);
    Str *src=NULL; int line=V.cur? luc_curline(V.cur,&src) : 0;
    if(src)
        snprintf(msg,sizeof msg,"%s:%d: %s",src->s,line,buf);
    else
        snprintf(msg,sizeof msg,"%s",buf);
    dg_runtime(msg,sizeof msg,buf);
    luc_throw(mkobj(LT_STR,str_fromc(msg)));
}
/* error("text") from LUC code: point at the call, keep the stack */
void luc_dg_user(const char *msg){
    Str *src=NULL; int line=V.cur? luc_curline(V.cur,&src) : 0;
    const char *head=msg;
    { const char *q=strstr(msg,": "); if(q&&src&&!strncmp(msg,src->s,strlen(src->s))) head=q+2; }
    dg_begin(msg,"raised");
    snprintf(g_dg.head,sizeof g_dg.head,"%s",head);
    dg_set(&g_dg.main,src?src->s:"?",line,0,0,"error(...) was called here");
    if(!dg_quiet()) dg_frames(V.cur);
}

/* object allocation */
static Obj *newobj(size_t sz,int type){
    Obj *o = (Obj*)lcalloc(sz);
    o->type=(unsigned char)type; o->marked=0;
    o->next=V.objects; V.objects=o;
    V.nalloc++;
    return o;
}

/* Metamethod names used on hot paths: interned once, kept alive in V.loaded. */
static Str *mm_cached(Str **slot,const char *name){
    if(*slot) return *slot;
    Str *s=str_fromc(name);
    if(V.loaded){ tab_set(V.loaded,mkobj(LT_STR,s),mkobj(LT_STR,s)); *slot=s; }
    return s;
}
static Str *g_mm_index, *g_mm_call, *g_mm_tostring, *g_mm_newindex;
#define MM_INDEX    mkobj(LT_STR,mm_cached(&g_mm_index,"__index"))
#define MM_NEWINDEX mkobj(LT_STR,mm_cached(&g_mm_newindex,"__newindex"))
#define MM_CALL     mkobj(LT_STR,mm_cached(&g_mm_call,"__call"))
#define MM_TOSTRING mkobj(LT_STR,mm_cached(&g_mm_tostring,"__tostring"))

/* interned strings */
static unsigned strhash(const char *s,int len){
    unsigned h=2166136261u;
    for(int i=0;i<len;i++){ h^=(unsigned char)s[i]; h*=16777619u; }
    return h;
}
static void strtab_grow(void){
    int oldcap=V.strcap, nc;
    if(oldcap<=0) nc=16;
    else {
        if(oldcap>INT_MAX/2){
            fputs("luc: too many interned strings\n",stderr);
            exit(1);
        }
        nc=oldcap*2;
    }
    if((size_t)nc > ((size_t)-1)/sizeof(Str*)) luc_error("out of memory");
    Str **nt = (Str**)lcalloc(sizeof(Str*)*(size_t)nc);
    for(int i=0;i<oldcap;i++){
        Str *s=V.strtab ? V.strtab[i] : NULL;
        while(s){ Str *nx=s->snext; unsigned k=s->hash&(unsigned)(nc-1);
                  s->snext=nt[k]; nt[k]=s; s=nx; }
    }
    free(V.strtab); V.strtab=nt; V.strcap=nc;
}
Str *str_new(const char *s,int len){
    if(len<0||!s) luc_error("invalid string");
    if(V.strcap <= 0 || !V.strtab) strtab_grow();
    unsigned h=strhash(s,len);
    unsigned k=h&(unsigned)(V.strcap-1);
    for(Str *p=V.strtab[k];p;p=p->snext)
        if(p->hash==h && p->len==len && memcmp(p->s,s,(size_t)len)==0) return p;
    if(V.nstr>=V.strcap-V.strcap/4-1) strtab_grow();
    k=h&(unsigned)(V.strcap-1);
    Str *ns=(Str*)lmalloc(sizeof(Str)+(size_t)len);
    ns->o.type=LT_STR; ns->o.marked=0; ns->o.next=NULL;
    ns->len=len; ns->hash=h;
    if(len) memcpy(ns->s,s,(size_t)len);
    ns->s[len]=0;
    ns->snext=V.strtab[k]; V.strtab[k]=ns;
    V.nstr++; V.nalloc++;
    return ns;
}
/* a..b without a temp buffer: FNV-1a is sequential, so hash(a..b) continues from a->hash */
Str *str_concat(Str *a,Str *b){
    if(b->len==0) return a;
    if(a->len==0) return b;
    if((long long)a->len+b->len > INT_MAX-16) luc_error("string too long");
    if(V.strcap <= 0 || !V.strtab) strtab_grow();
    int len=a->len+b->len;
    unsigned h=a->hash;
    for(int i=0;i<b->len;i++){ h^=(unsigned char)b->s[i]; h*=16777619u; }
    unsigned k=h&(unsigned)(V.strcap-1);
    for(Str *p=V.strtab[k];p;p=p->snext)
        if(p->hash==h && p->len==len && memcmp(p->s,a->s,(size_t)a->len)==0
           && memcmp(p->s+a->len,b->s,(size_t)b->len)==0) return p;
    if(V.nstr>=V.strcap-V.strcap/4-1) strtab_grow();
    k=h&(unsigned)(V.strcap-1);
    Str *ns=(Str*)lmalloc(sizeof(Str)+(size_t)len);
    ns->o.type=LT_STR; ns->o.marked=0; ns->o.next=NULL;
    ns->len=len; ns->hash=h;
    memcpy(ns->s,a->s,(size_t)a->len);
    memcpy(ns->s+a->len,b->s,(size_t)b->len);
    ns->s[len]=0;
    ns->snext=V.strtab[k]; V.strtab[k]=ns;
    V.nstr++; V.nalloc++;
    return ns;
}
/* Line of the instruction being run: frames keep savedpc = next instruction. */
int luc_curline(LucState *L,Str **src){
    if(L && L->nci>0){
        CallInfo *ci=&L->ci[L->nci-1];
        if(ci->cl && ci->cl->p && ci->savedpc){
            Proto *p=ci->cl->p;
            ptrdiff_t i=ci->savedpc-p->code-1;
            if(i>=0 && i<p->ncode){ if(src) *src=p->source; return p->lines[i]; }
        }
    }
    if(src) *src=L? L->cursource : NULL;
    return L? L->curline : 0;
}

/* constructors */
Table *tab_new(int islist){
    Table *t=(Table*)newobj(sizeof(Table), islist?LT_LIST:LT_TABLE);
    t->tid=++V.tidcounter;
    t->meta=NULL;
    return t;
}
Buffer *buf_new(int n){
    Buffer *b=(Buffer*)newobj(sizeof(Buffer),LT_BUFFER);
    b->len=n; b->b=(unsigned char*)lcalloc((size_t)(n>0?n:1));
    return b;
}
static Proto *proto_new(void){
    Proto *p=(Proto*)newobj(sizeof(Proto),LT_PROTO);
    p->maxstack=2; return p;
}
static Closure *closure_new(Proto *p){
    Closure *c=(Closure*)newobj(sizeof(Closure),LT_FUNC);
    c->p=p; c->nup=p->nup;
    c->up=(Upval**)lcalloc(sizeof(Upval*)*(size_t)(p->nup>0?p->nup:1));
    return c;
}
CFunc *cfunc_new(CFn fn,const char *name,int nup){
    CFunc *c=(CFunc*)newobj(sizeof(CFunc),LT_CFUNC);
    c->fn=fn; c->name=name; c->nup=nup;
    c->up = nup? (Value*)lcalloc(sizeof(Value)*(size_t)nup) : NULL;
    return c;
}
FileH *file_new(FILE *f,int isstd){
    FileH *h=(FileH*)newobj(sizeof(FileH),LT_FILE);
    h->f=f; h->isstd=isstd; h->closed=0; return h;
}
Socket *sock_new(intptr_t fd,int isserver){
    Socket *s=(Socket*)newobj(sizeof(Socket),LT_SOCKET);
    s->fd=fd; s->closed=0; s->isserver=(unsigned char)(isserver!=0); s->tlsctx=NULL;
    s->isws=0; s->rbuf=NULL; s->frag=NULL;
    s->rlen=s->rcap=s->fraglen=s->fragcap=0; return s;
}
LucState *state_new(int stacksize){
    LucState *L=(LucState*)newobj(sizeof(LucState),LT_CORO);
    L->stacksize=stacksize;
    L->stack=(Value*)lcalloc(sizeof(Value)*(size_t)stacksize);
    L->cicap=16; L->ci=(CallInfo*)lcalloc(sizeof(CallInfo)*16);
    L->status=CO_START;
    return L;
}
void ensure_stack(LucState *L,int need){
    if(need <= L->stacksize) return;
    if(need > LUC_MAXSTACK) luc_error("stack overflow");
    int ns=L->stacksize*2; while(ns<need) ns*=2;
    if(ns>LUC_MAXSTACK) ns=LUC_MAXSTACK;
    L->stack=(Value*)lrealloc(L->stack,sizeof(Value)*(size_t)ns);
    for(int i=L->stacksize;i<ns;i++) L->stack[i]=NIL;
    L->stacksize=ns;
}

/* tables */

static unsigned val_hash(Value v){
    switch(v.t){
        case LT_NIL:  return 0;
        case LT_BOOL: return v.u.b?1u:2u;
        case LT_NUM: {
            double d=v.u.n;
            if(isfinite(d) && d >= -0x1p63 && d < 0x1p63 && d == (double)(long long)d)
                return (unsigned)((long long)d)*2654435761u;
            unsigned char *p=(unsigned char*)&d; return strhash((char*)p,(int)sizeof d);
        }
        case LT_STR:  return AS_STR(v)->hash;
        default: { uintptr_t x=(uintptr_t)v.u.o; return (unsigned)(x>>3)*2654435761u; }
    }
}
int val_rawequal(Value a,Value b){
    if(a.t!=b.t) return 0;
    switch(a.t){
        case LT_NIL:  return 1;
        case LT_BOOL: return a.u.b==b.u.b;
        case LT_NUM:  return a.u.n==b.u.n;
        default:      return a.u.o==b.u.o;   /* strings are interned */
    }
}

static void hash_grow(Table *t);

static Entry *hash_find(Table *t,Value k){
    if(t->ecap==0) return NULL;
    unsigned i=val_hash(k)&(unsigned)(t->ecap-1);
    for(;;){
        Entry *e=&t->ents[i];
        if(e->k.t==LT_NIL) return NULL;              /* empty slot: not found */
        if(val_rawequal(e->k,k)) return e;
        i=(i+1)&(unsigned)(t->ecap-1);
    }
}
/* String keys are interned and cache their hash: a pointer compare finds them. */
static inline Entry *hash_find_str(const Table *t,const Str *s){
    if(t->ecap==0) return NULL;
    unsigned m=(unsigned)(t->ecap-1), i=s->hash&m;
    for(;;){
        Entry *e=&t->ents[i];
        if(e->k.t==LT_STR){ if(e->k.u.o==(const Obj*)s) return e; }
        else if(e->k.t==LT_NIL) return NULL;
        i=(i+1)&m;
    }
}
static void hash_set(Table *t,Value k,Value v){
    Entry *e= k.t==LT_STR? hash_find_str(t,AS_STR(k)) : hash_find(t,k);
    if(e){ e->v=v; return; }
    if(v.t==LT_NIL) return;
    if(t->ecap==0 || (t->ecount+1)*4 >= t->ecap*3) hash_grow(t);
    unsigned i=val_hash(k)&(unsigned)(t->ecap-1);
    while(t->ents[i].k.t!=LT_NIL) i=(i+1)&(unsigned)(t->ecap-1);
    t->ents[i].k=k; t->ents[i].v=v; t->ecount++;
}
/* Rehash when full. Keys set to nil stay behind as dead slots and are dropped here, so the
   new size follows the LIVE count: a table with heavy add/remove churn must not keep doubling. */
static void hash_grow(Table *t){
    int nc=8, live=0;
    for(int i=0;i<t->ecap;i++) if(t->ents[i].k.t!=LT_NIL && t->ents[i].v.t!=LT_NIL) live++;
    while(nc < (live+1)*2){                     /* <= 50% full right after the rehash */
        if(nc > INT_MAX/2) luc_error("out of memory");
        nc*=2;
    }
    Entry *old=t->ents; int oc=t->ecap;
    if((size_t)nc > ((size_t)-1)/sizeof(Entry)) luc_error("out of memory");
    t->ents=(Entry*)lcalloc(sizeof(Entry)*(size_t)nc);
    t->ecap=nc; t->ecount=0;
    for(int i=0;i<oc;i++)
        if(old[i].k.t!=LT_NIL && old[i].v.t!=LT_NIL) hash_set(t,old[i].k,old[i].v);
    free(old);
}

static int arr_index(Value k,int *out){
    if(k.t!=LT_NUM) return 0;
    double d=k.u.n;
    if(d!=floor(d) || d<1 || d>2147483000.0) return 0;
    *out=(int)d; return 1;
}
static void arr_reserve(Table *t,int n){
    if(n<=t->acap) return;
    if(n<0) luc_error("out of memory");
    int nc;
    if(t->acap==0) nc=8;
    else {
        if(t->acap > INT_MAX/2) luc_error("out of memory");
        nc=t->acap*2;
    }
    while(nc < n){
        if(nc > INT_MAX/2) luc_error("out of memory");
        nc *= 2;
    }
    if((size_t)nc > ((size_t)-1)/sizeof(Value)) luc_error("out of memory");
    t->arr=(Value*)lrealloc(t->arr,sizeof(Value)*(size_t)nc);
    for(int i=t->acap;i<nc;i++) t->arr[i]=NIL;
    t->acap=nc;
}

Value tab_get(Table *t,Value k){
    int i;
    if(k.t==LT_STR){ Entry *e=hash_find_str(t,AS_STR(k)); return e? e->v : NIL; }
    if(arr_index(k,&i)){
        if(i>=1 && i<=t->alen) return t->arr[i-1];
    }
    if(k.t==LT_NIL) return NIL;
    Entry *e=hash_find(t,k);
    return e? e->v : NIL;
}
void tab_set(Table *t,Value k,Value v){
    int i;
    if(k.t==LT_NIL) luc_error("table index is nil");
    if(k.t==LT_NUM && k.u.n!=k.u.n) luc_error("table index is NaN");
    if(arr_index(k,&i)){
        if(i>=1 && i<=t->alen){ t->arr[i-1]=v;
            while(t->alen>0 && t->arr[t->alen-1].t==LT_NIL) t->alen--;
            return; }
        if(i==t->alen+1 && v.t!=LT_NIL){
            arr_reserve(t,i); t->arr[i-1]=v; t->alen=i;
/* migrate following integer keys out of the hash part */
            for(;;){
                Value nk=mknum((double)(t->alen+1));
                Entry *e=hash_find(t,nk);
                if(!e || e->v.t==LT_NIL) break;
                arr_reserve(t,t->alen+1);
                t->arr[t->alen]=e->v; t->alen++; e->v=NIL;
            }
            return;
        }
    }
    hash_set(t,k,v);
}
int tab_len(Table *t){
    int n=t->alen;
    while(n>0 && t->arr[n-1].t==LT_NIL) n--;
    return n;
}
/* list helpers */
void list_push(Table *t,Value v){
    arr_reserve(t,t->alen+1); t->arr[t->alen++]=v;
}
void list_insert(Table *t,int pos,Value v){
    int n=t->alen;
    if(pos<1) pos=1;
    if(pos>n+1) pos=n+1;
    arr_reserve(t,n+1);
    for(int i=n;i>=pos;i--) t->arr[i]=t->arr[i-1];
    t->arr[pos-1]=v; t->alen=n+1;
}
Value list_removeat(Table *t,int pos){
    int n=t->alen;
    if(n==0) return NIL;
    if(pos<1||pos>n) return NIL;
    Value v=t->arr[pos-1];
    for(int i=pos-1;i<n-1;i++) t->arr[i]=t->arr[i+1];
    t->arr[n-1]=NIL; t->alen=n-1;
    return v;
}

/* Iterate array then hash */
int tab_next(Table *t,Value key,Value *ok,Value *ov){
    int i, start=0;
    if(key.t==LT_NIL) start=0;
    else if(arr_index(key,&i) && i>=1 && i<=t->alen) start=i;
    else {
        Entry *e=hash_find(t,key);
        if(!e) return 0;
        start=t->alen+(int)(e-t->ents)+1;
    }
    for(i=start;i<t->alen;i++)
        if(t->arr[i].t!=LT_NIL){ *ok=mknum((double)(i+1)); *ov=t->arr[i]; return 1; }
    for(i=start-t->alen;i<t->ecap;i++){
        if(i<0) i=0;
        if(t->ents[i].k.t!=LT_NIL && t->ents[i].v.t!=LT_NIL){
            *ok=t->ents[i].k; *ov=t->ents[i].v; return 1; }
    }
    return 0;
}

/* garbage collector */

static void mark_value(Value v);

static void mark_obj(Obj *o){
    if(!o || o->marked) return;
    o->marked=1;
    switch(o->type){
        case LT_STR: break;
        case LT_TABLE: case LT_LIST: {
            Table *t=(Table*)o;
            for(int i=0;i<t->alen;i++) mark_value(t->arr[i]);
            for(int i=0;i<t->ecap;i++){ mark_value(t->ents[i].k); mark_value(t->ents[i].v); }
            if(t->meta) mark_obj((Obj*)t->meta);
            break; }
        case LT_PROTO: {
            Proto *p=(Proto*)o;
            for(int i=0;i<p->nk;i++) mark_value(p->k[i]);
            for(int i=0;i<p->np;i++) mark_obj((Obj*)p->p[i]);
            if(p->name)  mark_obj((Obj*)p->name);
            if(p->source)mark_obj((Obj*)p->source);
            for(int i=0;i<p->nlocv;i++) if(p->locv[i].name) mark_obj((Obj*)p->locv[i].name);
            if(p->upnm) for(int i=0;i<p->nup;i++) if(p->upnm[i]) mark_obj((Obj*)p->upnm[i]);
            break; }
        case LT_FUNC: {
            Closure *c=(Closure*)o;
            mark_obj((Obj*)c->p);
            for(int i=0;i<c->nup;i++) mark_obj((Obj*)c->up[i]);
            break; }
        case LT_CFUNC: {
            CFunc *c=(CFunc*)o;
            for(int i=0;i<c->nup;i++) mark_value(c->up[i]);
            break; }
        case LT_UPVAL: {
            Upval *u=(Upval*)o;
            if(u->isclosed) mark_value(u->closed);
            else mark_obj((Obj*)u->L);
            break; }
        case LT_CORO: {
            LucState *L=(LucState*)o;
            for(int i=0;i<L->stacksize;i++) mark_value(L->stack[i]);
            for(int i=0;i<L->nci;i++) mark_obj((Obj*)L->ci[i].cl);
            for(Upval *u=L->openupv;u;u=u->next) mark_obj((Obj*)u);
            if(L->resumer) mark_obj((Obj*)L->resumer);
            if(L->cursource) mark_obj((Obj*)L->cursource);
            break; }
        default: break;
    }
}
static void mark_value(Value v){
    if(v.t>=LT_STR && v.u.o) mark_obj(v.u.o);
}

static void free_obj(Obj *o){
    switch(o->type){
        case LT_TABLE: case LT_LIST: { Table*t=(Table*)o; free(t->arr); free(t->ents); break; }
        case LT_PROTO: { Proto*p=(Proto*)o; free(p->code); free(p->lines); free(p->k); free(p->p); free(p->locv); free(p->upnm); break; }
        case LT_FUNC:  { Closure*c=(Closure*)o; free(c->up); break; }
        case LT_CFUNC: { CFunc*c=(CFunc*)o; free(c->up); break; }
        case LT_BUFFER:{ Buffer*b=(Buffer*)o; free(b->b); break; }
        case LT_CORO:  { LucState*L=(LucState*)o; free(L->stack); free(L->ci); break; }
        case LT_FILE:  { FileH*f=(FileH*)o; if(f->f && !f->isstd && !f->closed){ if(f->ispipe){
#if defined(_WIN32)
            _pclose(f->f);
#else
            pclose(f->f);
#endif
        } else fclose(f->f); } break; }
        case LT_SOCKET: { Socket*s=(Socket*)o; if(!s->closed) net_socket_close_fd(s); break; }
        default: break;
    }
    free(o);
}

void gc_collect(void){
    if(V.gcoff) return;
    if(getenv("LUC_NOGC")) return;   /* debug escape hatch, off by default */
/* mark roots */
    mark_obj((Obj*)V.globals);
    mark_obj((Obj*)V.stringlib); mark_obj((Obj*)V.listmeta);
    mark_obj((Obj*)V.bufferlib); mark_obj((Obj*)V.filelib);
    if(V.socklib) mark_obj((Obj*)V.socklib);
    if(V.listcore) mark_obj((Obj*)V.listcore);
    if(V.tabmeta) mark_obj((Obj*)V.tabmeta);
    mark_obj((Obj*)V.mainco);
    if(V.loaded) mark_obj((Obj*)V.loaded);
    for(LucState *c=V.cur;c;c=c->resumer) mark_obj((Obj*)c);
    for(int i=0;i<V.nsched;i++) mark_obj((Obj*)V.sched[i].co);
    mark_value(V.errval);

/* sweep non-string objects */
    Obj **pp=&V.objects;
    while(*pp){
        Obj *o=*pp;
        if(o->marked){ o->marked=0; pp=&o->next; }
        else { *pp=o->next; free_obj(o); V.nalloc--; }
    }
/* sweep interned strings */
    for(int i=0;i<V.strcap;i++){
        Str **sp=&V.strtab[i];
        while(*sp){
            Str *s=*sp;
            if(s->o.marked){ s->o.marked=0; sp=&s->snext; }
            else { *sp=s->snext; free(s); V.nstr--; V.nalloc--; }
        }
    }
    V.gcthresh = V.nalloc*2 + 4096;
}

/* conversions / printing */

const char *type_name(Value v){
    switch(v.t){
        case LT_NIL:return "nil"; case LT_BOOL:return "boolean";
        case LT_NUM:return "number"; case LT_STR:return "string";
        case LT_TABLE:return "table"; case LT_LIST:return "list";
        case LT_FUNC: case LT_CFUNC:return "function";
        case LT_BUFFER:return "buffer"; case LT_CORO:return "thread";
        case LT_FILE:return "file"; case LT_SOCKET:return "socket";
    }
    return "userdata";
}
void num2str(double n,char *buf,size_t sz){
    if(n!=n){ snprintf(buf,sz,"nan"); return; }
    if(n==HUGE_VAL){ snprintf(buf,sz,"inf"); return; }
    if(n==-HUGE_VAL){ snprintf(buf,sz,"-inf"); return; }
    if(n==floor(n) && fabs(n)<1e15){
        /* integers: hand-rolled itoa (snprintf dominated "k" .. i style code) */
        long long v=(long long)n; char tmp[24]; int k=0;
        unsigned long long u = v<0? (unsigned long long)(-v) : (unsigned long long)v;
        do { tmp[k++]=(char)('0'+u%10); u/=10; } while(u);
        if(v<0) tmp[k++]='-';
        if((size_t)k+1>sz){ snprintf(buf,sz,"%lld",v); return; }
        for(int i=0;i<k;i++) buf[i]=tmp[k-1-i];
        buf[k]=0; return;
    }
    /* shortest form that reads back as the same double: 0.1 -> "0.1", not 0.10000000000000001 */
    for(int prec=15;prec<=17;prec++){
        snprintf(buf,sz,"%.*g",prec,n);
        if(prec==17 || strtod(buf,NULL)==n) return;
    }
}
int str2num(const char *s,int len,double *out){
    char tmp[128]; char *end;
    if(len<=0||len>=(int)sizeof tmp) return 0;
    memcpy(tmp,s,(size_t)len); tmp[len]=0;
    char *p=tmp; while(*p&&isspace((unsigned char)*p)) p++;
    if(!*p) return 0;
    double d;
    if((p[0]=='0')&&(p[1]=='x'||p[1]=='X')) d=(double)strtoll(p,&end,16);
    else if(p[0]=='-'&&p[1]=='0'&&(p[2]=='x'||p[2]=='X')) d=-(double)strtoll(p+1,&end,16);
    else d=strtod(p,&end);
    if(end==p) return 0;
    while(*end&&isspace((unsigned char)*end)) end++;
    if(*end) return 0;
    *out=d; return 1;
}

static Str *v2str(Value v,int depth);
static Value meta_callv(LucState *L,Value f,Value *args,int n);   /* fwd: VM */

static Str *list_tostr(Table *t,int depth){
/* pretty-print lists: [1, 2, 3] */
    size_t cap=64,len=0; char *b=(char*)lmalloc(cap);
    #define PUT(str,n) do{ size_t _n=(size_t)(n); if(len+_n+1>cap){ while(len+_n+1>cap) cap*=2; b=(char*)lrealloc(b,cap);} memcpy(b+len,(str),_n); len+=_n; }while(0)
    PUT("[",1);
    for(int i=0;i<t->alen;i++){
        if(i){ PUT(", ",2); }
        Value e=t->arr[i];
        if(e.t==LT_STR){ PUT("\"",1); PUT(AS_STR(e)->s,AS_STR(e)->len); PUT("\"",1); }
        else { Str *s=v2str(e,depth+1); PUT(s->s,s->len); }
    }
    PUT("]",1); b[len]=0;
    Str *r=str_new(b,(int)len); free(b);
    #undef PUT
    return r;
}

static Str *dict_tostr(Table *t,int depth){
/* pretty-print dicts: {key: value} */
    size_t cap=64,len=0; char *b=(char*)lmalloc(cap);
    #define PUTD(str,n) do{ size_t _n=(size_t)(n); if(len+_n+1>cap){ while(len+_n+1>cap) cap*=2; b=(char*)lrealloc(b,cap);} memcpy(b+len,(str),_n); len+=_n; }while(0)
    int first=1;
    PUTD("{",1);
    for(int i=0;i<t->alen;i++){
        if(!first) PUTD(", ",2);
        first=0;
        Str *ks=v2str(mknum((double)(i+1)),depth+1); PUTD(ks->s,ks->len);
        PUTD(": ",2);
        Value e=t->arr[i];
        if(e.t==LT_STR){ PUTD("\"",1); PUTD(AS_STR(e)->s,AS_STR(e)->len); PUTD("\"",1); }
        else { Str *s=v2str(e,depth+1); PUTD(s->s,s->len); }
    }
    for(int i=0;i<t->ecap;i++){
        if(t->ents[i].k.t==LT_NIL || t->ents[i].v.t==LT_NIL) continue;
        if(!first) PUTD(", ",2);
        first=0;
        Value k=t->ents[i].k;
        if(k.t==LT_STR){ PUTD("\"",1); PUTD(AS_STR(k)->s,AS_STR(k)->len); PUTD("\"",1); }
        else { Str *ks=v2str(k,depth+1); PUTD(ks->s,ks->len); }
        PUTD(": ",2);
        Value e=t->ents[i].v;
        if(e.t==LT_STR){ PUTD("\"",1); PUTD(AS_STR(e)->s,AS_STR(e)->len); PUTD("\"",1); }
        else { Str *s=v2str(e,depth+1); PUTD(s->s,s->len); }
    }
    PUTD("}",1); b[len]=0;
    Str *r=str_new(b,(int)len); free(b);
    #undef PUTD
    return r;
}

static Str *v2str(Value v,int depth){
    char buf[80];
    if(depth>6) return str_fromc("...");
    switch(v.t){
        case LT_NIL:  return str_fromc("nil");
        case LT_BOOL: return str_fromc(v.u.b?"true":"false");
        case LT_NUM:  num2str(v.u.n,buf,sizeof buf); return str_fromc(buf);
        case LT_STR:  return AS_STR(v);
        case LT_LIST: return list_tostr(AS_TAB(v),depth);
        default: {
            if(v.t==LT_TABLE){
                Table *t=AS_TAB(v);
                if(t->meta){
                    Value h=tab_get(t->meta,MM_TOSTRING);
                    if(h.t==LT_FUNC||h.t==LT_CFUNC){
                        Value r=meta_callv(V.cur,h,(Value[]){v},1);
                        if(r.t==LT_STR) return AS_STR(r);
                        if(r.t==LT_NUM||r.t==LT_BOOL) return tostr(r);
                    }
                }
                return dict_tostr(t,depth);
            }
            snprintf(buf,sizeof buf,"%s: %p",type_name(v),(void*)v.u.o);
            return str_fromc(buf);
        }
    }
}
Str *tostr(Value v){ return v2str(v,0); }

/* lexer, AST, parser, bytecode, compiler, VM */

enum {
    TK_EOF=256, TK_NAME, TK_NUMBER, TK_STRING,
    TK_AND, TK_BREAK, TK_DO, TK_ELSE, TK_ELSEIF, TK_END, TK_FALSE, TK_FOR,
    TK_FUNCTION, TK_IF, TK_IN, TK_CREATE, TK_NIL, TK_NOT, TK_OR, TK_REPEAT,
    TK_RETURN, TK_THEN, TK_TRUE, TK_UNTIL, TK_WHILE, TK_IMPORT, TK_AS,
    TK_COMMAND, TK_RUN, TK_MAKE, TK_GET, TK_PACK,
    TK_CONCAT, TK_DOTS, TK_EQ, TK_NE, TK_LE, TK_GE,
    TK_ADDEQ, TK_SUBEQ, TK_MULEQ, TK_DIVEQ
};

static const char *const kwnames[] = {
    "and","break","do","else","elseif","end","false","for","function","if",
    "in","create","nil","not","or","repeat","return","then","true","until","while","import","as",
    "command","run","make","get","pack"
};

#define NKW 28

typedef struct {
    const char *p, *end;
    int line;
    Str *source;
    int strict;           /* !strict: lexer-level checks (True/False/None) */
/* current token */
    int t; double num; Str *str; int tline;
/* lookahead */
    int has_ahead; int at; double anum; Str *astr; int atline;
/* where tokens sit in the text, for error reports (caret under the token) */
    const char *buf;                     /* start of the text */
    const char *tok0; int tok0line;      /* token being scanned */
    const char *tp; int tlen, tpline;    /* current token */
    const char *ap; int alen, apline;    /* lookahead token */
    const char *pe; int peline;          /* end of the token before the current one */
/* blocks opened and not yet closed ('if' ... 'end'), so "'end' expected" can point at them */
    struct { int tok, line; const char *at; int paren; } open[64];
    int nopen, pdepth, pendhdr, lasttok;
    const char *strayend; int strayline;  /* an 'end' that closes nothing */
} Lexer;

/* byte column (1-based) of `at` on its line */
static int dg_bytecol(const char *buf,const char *at){
    const char *p=at;
    if(!buf||!at||at<buf) return 0;
    while(p>buf&&p[-1]!='\n') p--;
    return (int)(at-p)+1;
}
/* headline + help from a "X is Lua syntax - do Y" style message */
static void dg_split_hint(const char *msg){
    const char *d=strstr(msg," - ");
    if(d&&(strstr(msg,"Lua")||strstr(msg,"removed")||strstr(msg,"strict")||strstr(msg,"did you mean")||strstr(msg,"LUC"))){
        snprintf(g_dg.head,sizeof g_dg.head,"%.*s",(int)(d-msg),msg);
        dg_help("%s",d+3);
    } else snprintf(g_dg.head,sizeof g_dg.head,"%s",msg);
}
static void lex_error(Lexer *lx,const char *msg){
    char b[512];
    snprintf(b,sizeof b,"%s:%d: %s",lx->source->s,lx->line,msg);
    dg_begin(b,"syntax");
    dg_split_hint(msg);
    if(lx->tok0&&lx->tok0line==lx->line){
        int len=(int)(lx->p-lx->tok0); if(len<1) len=1;
        dg_set(&g_dg.main,lx->source->s,lx->line,dg_bytecol(lx->buf,lx->tok0),len,"");
    } else if(lx->tok0){
        dg_set(&g_dg.main,lx->source->s,lx->tok0line,dg_bytecol(lx->buf,lx->tok0),1,"");
        if(strstr(msg,"unfinished")) snprintf(g_dg.main.label,sizeof g_dg.main.label,"starts here and is never closed");
    } else dg_set(&g_dg.main,lx->source->s,lx->line,0,0,"");
    if(strstr(msg,"unfinished string")){
        snprintf(g_dg.main.label,sizeof g_dg.main.label,"this text is never closed");
        dg_help("put the closing quote on the same line - for text over several lines use [=[ ... ]=]");
    }
    if(strstr(msg,"is Lua syntax")&&!g_dg.main.label[0]) snprintf(g_dg.main.label,sizeof g_dg.main.label,"this is Lua, not LUC");
    luc_throw(mkobj(LT_STR,str_fromc(b)));
}

static int lx_check_kw(Lexer *lx,const char *s,int len){
    for(int i=0;i<NKW;i++)
        if((int)strlen(kwnames[i])==len && memcmp(kwnames[i],s,(size_t)len)==0)
            return TK_AND+i;
    if(len==5 && memcmp(s,"local",5)==0)
        lex_error(lx,"'local' is Lua syntax - LUC declares variables with 'create'");
    return TK_NAME;
}

/* Long bracket [=[ ]=]: plain [[ ]] is a list, so strings need '=' */
static int lx_long_level(Lexer *lx,int incomment){
    const char *p=lx->p;
    if(*p!='[') return -1;
    const char *q=p+1; int lvl=0;
    while(q<lx->end && *q=='='){ lvl++; q++; }
    if(q<lx->end && *q=='[' && (lvl>0 || incomment)) return lvl;
    return -1;
}
static Str *lx_long_string(Lexer *lx,int lvl){
    lx->p += 2+lvl;                       /* skip [===[ */
    if(lx->p<lx->end && *lx->p=='\n'){ lx->line++; lx->p++; }
    const char *start=lx->p;
    for(;;){
        if(lx->p>=lx->end) lex_error(lx,"unfinished long string");
        if(*lx->p==']'){
            const char *q=lx->p+1; int n=0;
            while(q<lx->end && *q=='='){ n++; q++; }
            if(n==lvl && q<lx->end && *q==']'){
                Str *s=str_new(start,(int)(lx->p-start));
                lx->p=q+1; return s;
            }
        }
        if(*lx->p=='\n') lx->line++;
        lx->p++;
    }
}

static int lx_scan(Lexer *lx,double *num,Str **str){
    for(;;){
        if(lx->p>=lx->end){ lx->tok0=lx->end; lx->tok0line=lx->line; return TK_EOF; }
        char c=*lx->p;
        if(c=='\n'){ lx->line++; lx->p++; continue; }
        if(c==' '||c=='\t'||c=='\r'||c=='\f'||c=='\v'){ lx->p++; continue; }
        if(c=='-'&&lx->p+1<lx->end&&lx->p[1]=='-'){
            lx->p+=2;
            if(lx->p<lx->end&&*lx->p=='['){
                int lvl=lx_long_level(lx,1);
                if(lvl>=0){ lx_long_string(lx,lvl); continue; }
            }
            while(lx->p<lx->end&&*lx->p!='\n') lx->p++;
            continue;
        }
        break;
    }
    lx->tok0=lx->p; lx->tok0line=lx->line;
    char c=*lx->p;
/* identifiers / keywords */
    if(isalpha((unsigned char)c)||c=='_'){
        const char *s=lx->p;
        while(lx->p<lx->end&&(isalnum((unsigned char)*lx->p)||*lx->p=='_')) lx->p++;
        int len=(int)(lx->p-s);
        int t=lx_check_kw(lx,s,len);
        if(t==TK_NAME){
            *str=str_new(s,len);
            if(lx->strict){
                /* !strict: reject True/False/None with hint, avoid silent nil */
                if((len==4 && memcmp(s,"True",4)==0) || (len==5 && memcmp(s,"False",5)==0))
                    lex_error(lx,"strict: use lowercase 'true'/'false', not 'True'/'False'");
                if(len==4 && memcmp(s,"None",4)==0)
                    lex_error(lx,"strict: use 'nil', not 'None'");
                if(len==9 && memcmp(s,"undefined",9)==0)
                    lex_error(lx,"strict: use 'nil', not 'undefined'");
            }
        }
        return t;
    }
/* numbers */
    if(isdigit((unsigned char)c)||(c=='.'&&lx->p+1<lx->end&&isdigit((unsigned char)lx->p[1]))){
        const char *s=lx->p;
        if(c=='0'&&lx->p+1<lx->end&&(lx->p[1]=='x'||lx->p[1]=='X')){
            const char *hex=s+2;
            lx->p+=2;
            if(lx->p>=lx->end||!isxdigit((unsigned char)*lx->p))
                lex_error(lx,"malformed hex number");
            while(lx->p<lx->end&&isxdigit((unsigned char)*lx->p)) lx->p++;
            errno=0;
            char *hend=NULL;
            unsigned long long hv=strtoull(hex,&hend,16);
            if(hend!=lx->p) lex_error(lx,"malformed hex number");
            if(errno==ERANGE) lex_error(lx,"hex number out of range");
            *num=(double)hv;
            return TK_NUMBER;
        }
        while(lx->p<lx->end&&isdigit((unsigned char)*lx->p)) lx->p++;
        if(lx->p<lx->end&&*lx->p=='.'){ lx->p++;
            while(lx->p<lx->end&&isdigit((unsigned char)*lx->p)) lx->p++; }
        if(lx->p<lx->end&&(*lx->p=='e'||*lx->p=='E')){
            lx->p++;
            if(lx->p<lx->end&&(*lx->p=='+'||*lx->p=='-')) lx->p++;
            int hasdig=0;
            while(lx->p<lx->end&&isdigit((unsigned char)*lx->p)){ lx->p++; hasdig=1; }
            if(!hasdig) lex_error(lx,"malformed number");
        }
        char tmp[64]; int len=(int)(lx->p-s);
        if(len>=(int)sizeof tmp) lex_error(lx,"malformed number");
        memcpy(tmp,s,(size_t)len); tmp[len]=0;
        char *tnumend=NULL;
        *num=strtod(tmp,&tnumend);
        if(tnumend!=tmp+len) lex_error(lx,"malformed number");
        return TK_NUMBER;
    }
/* short strings */
    if(c=='"'||c=='\''){
        char quote=c; lx->p++;
        size_t cap=32,len=0; char *b=(char*)lmalloc(cap);
        #define ADD(ch) do{ if(len+1>=cap){cap*=2;b=(char*)lrealloc(b,cap);} b[len++]=(char)(ch);}while(0)
        while(lx->p<lx->end && *lx->p!=quote){
            char ch=*lx->p;
            if(ch=='\n') lex_error(lx,"unfinished string");
            if(ch=='\\'){
                lx->p++;
                if(lx->p>=lx->end) lex_error(lx,"unfinished string");
                char e=*lx->p++;
                switch(e){
                    case 'n': ADD('\n'); break;  case 't': ADD('\t'); break;
                    case 'r': ADD('\r'); break;  case 'a': ADD('\a'); break;
                    case 'b': ADD('\b'); break;  case 'f': ADD('\f'); break;
                    case 'v': ADD('\v'); break;  case '\\':ADD('\\'); break;
                    case '"': ADD('"');  break;  case '\'':ADD('\''); break;
                    case '\n': ADD('\n'); lx->line++; break;
                    case 'x': { int v0=0,i;
                        for(i=0;i<2&&lx->p<lx->end&&isxdigit((unsigned char)*lx->p);i++){
                            char h=*lx->p++;
                            v0=v0*16+(isdigit((unsigned char)h)?h-'0':(tolower(h)-'a'+10));
                        }
                        ADD(v0); break; }
                    case 'z': while(lx->p<lx->end&&isspace((unsigned char)*lx->p)){
                                  if(*lx->p=='\n') lx->line++;
                                  lx->p++; }
                              break;
                    default:
                        if(isdigit((unsigned char)e)){
                            int v0=e-'0',i;
                            for(i=0;i<2&&lx->p<lx->end&&isdigit((unsigned char)*lx->p);i++)
                                v0=v0*10+(*lx->p++-'0');
                            ADD(v0);
                        } else lex_error(lx,"invalid escape sequence");
                }
            } else { ADD(ch); lx->p++; }
        }
        if(lx->p>=lx->end) lex_error(lx,"unfinished string");
        lx->p++;
        *str=str_new(b,(int)len); free(b);
        #undef ADD
        return TK_STRING;
    }
/* long strings [=[ ]=] */
    if(c=='['){
        int lvl=lx_long_level(lx,0);
        if(lvl>0){ *str=lx_long_string(lx,lvl); return TK_STRING; }
    }
/* operators */
    lx->p++;
    switch(c){
        case '=': if(lx->p<lx->end&&*lx->p=='='){lx->p++;return TK_EQ;} return '=';
        case '~': if(lx->p<lx->end&&*lx->p=='=')
                      lex_error(lx,"'~=' is Lua syntax - LUC compares with '!='");
                  lex_error(lx,"unexpected '~'"); break;
        case '!': if(lx->p<lx->end&&*lx->p=='='){lx->p++;return TK_NE;} lex_error(lx,"unexpected '!' (not equal is '!=', negation is 'not')"); break;
        case '<': if(lx->p<lx->end&&*lx->p=='='){lx->p++;return TK_LE;} return '<';
        case '>': if(lx->p<lx->end&&*lx->p=='='){lx->p++;return TK_GE;} return '>';
        case '+': if(lx->p<lx->end&&*lx->p=='='){lx->p++;return TK_ADDEQ;}
                  if(lx->p<lx->end&&*lx->p=='#'){lx->p++;return TK_CONCAT;}   /* +# joins strings */
                  return '+';
        case '-': if(lx->p<lx->end&&*lx->p=='='){lx->p++;return TK_SUBEQ;} return '-';
        case '*': if(lx->p<lx->end&&*lx->p=='='){lx->p++;return TK_MULEQ;} return '*';
        case '/': if(lx->p<lx->end&&*lx->p=='='){lx->p++;return TK_DIVEQ;} return '/';
        case '#': lex_error(lx,"'#' is Lua syntax - LUC gets lengths with len(x)"); break;
        case '.':
            if(lx->p<lx->end&&*lx->p=='.'){
                lx->p++;
                if(lx->p<lx->end&&*lx->p=='.'){ lx->p++; return TK_DOTS; }
                lex_error(lx,"'..' is Lua syntax - LUC joins strings with '+#' (\"a\" +# \"b\")");
            }
            return '.';
        default: return (unsigned char)c;
    }
    return TK_EOF;
}

/* keep the stack of open blocks in step with the tokens: if/while/repeat/function/command
   and a lone 'do' open one, 'end' closes it; create.function( is closed by its ')' */
static void lx_track(Lexer *lx,int t){
    int prev=lx->lasttok, opens=0;
    lx->lasttok=t;
    if(t=='('){ lx->pdepth++; return; }
    if(t==')'){
        lx->pdepth--;
        if(lx->nopen>0&&lx->open[lx->nopen-1].paren&&lx->open[lx->nopen-1].paren==lx->pdepth+1) lx->nopen--;
        return;
    }
    if(t==TK_WHILE||t==TK_REPEAT){ opens=1; lx->pendhdr++; }
    else if(t==TK_DO){ if(lx->pendhdr>0) lx->pendhdr--; else opens=1; }
    else if(t==TK_IF||t==TK_COMMAND) opens=1;
    else if(t==TK_FUNCTION) opens=(prev=='.')?2:1;      /* create.function( */
    else if(t==TK_END){
        /* skip create.function( entries: they close with ')' */
        if(lx->nopen>0&&!lx->open[lx->nopen-1].paren) lx->nopen--;
        else if(lx->nopen==0&&!lx->strayend){ lx->strayend=lx->tok0; lx->strayline=lx->tok0line; }
        return;
    }
    if(opens&&lx->nopen<64){
        lx->open[lx->nopen].tok=t; lx->open[lx->nopen].line=lx->tok0line;
        lx->open[lx->nopen].at=lx->tok0;
        lx->open[lx->nopen].paren=opens==2?lx->pdepth+1:0;
        lx->nopen++;
    }
}
static void lx_next(Lexer *lx){
    if(lx->tp){ lx->pe=lx->tp+lx->tlen; lx->peline=lx->tline; }
    lx->tline=lx->line;
    if(lx->has_ahead){
        lx->t=lx->at; lx->num=lx->anum; lx->str=lx->astr; lx->tline=lx->atline;
        lx->tp=lx->ap; lx->tlen=lx->alen; lx->tpline=lx->apline;
        lx->has_ahead=0; return;
    }
    lx->t=lx_scan(lx,&lx->num,&lx->str);
    lx->tline=lx->line;
    lx->tp=lx->tok0; lx->tlen=(int)(lx->p-lx->tok0); lx->tpline=lx->tok0line;
    lx_track(lx,lx->t);
}
static int lx_peek(Lexer *lx){
    if(!lx->has_ahead){
        int sl=lx->line;
        lx->at=lx_scan(lx,&lx->anum,&lx->astr);
        lx->atline=lx->line; lx->has_ahead=1; (void)sl;
        lx->ap=lx->tok0; lx->alen=(int)(lx->p-lx->tok0); lx->apline=lx->tok0line;
        lx_track(lx,lx->at);
    }
    return lx->at;
}

/* 7. AST */

typedef enum {
    E_NIL,E_TRUE,E_FALSE,E_NUM,E_STR,E_VARARG,E_NAME,E_INDEX,E_SLICE,
    E_CALL,E_METHCALL,E_FUNC,E_TABLE,E_LIST,E_BIN,E_UN,E_AND,E_OR
} EKind;

typedef struct Expr Expr;
typedef struct Stat Stat;
typedef struct Block Block;
typedef struct FuncBody FuncBody;

typedef struct { Expr **e; int n,cap; } EList;
typedef struct { Expr **k; Expr **v; int n,cap; } FieldList;

struct Expr {
    EKind k; int line, op;
    double num; Str *str, *name;
    Expr *a,*b,*c;
    EList args;
    FieldList fields;
    FuncBody *fb;
};
struct Block { Stat **s; int n,cap; };
struct FuncBody { Str *name; Str **params; int nparams,isvararg,line; Block *body; int is_command; };

typedef enum {
    S_LOCAL,S_ASSIGN,S_CALL,S_DO,S_WHILE,S_REPEAT,S_IF,
    S_NUMFOR,S_GENFOR,S_RANGE,S_ITER,S_LOCALFUNC,S_RETURN,S_BREAK
} SKind;

struct Stat {
    SKind k; int line;
    int is_import;        /* S_ASSIGN generated by `import` (allowed to bind globals in !strict) */
    int is_libs_import;   /* S_DO that is exactly `import libs` (may precede `make`) */
    Str **names; int nnames;
    EList lhs,rhs;
    Block *body,*body2;
    Expr *e1,*e2,*e3;
    struct { Expr **cond; Block **blk; int n,cap; } clauses;
    Block *elseblk;
    FuncBody *fb;
    int is_preset;        /* `create preset`: moved to the top of its block (pure data) */
    Str *waitfn;          /* connect(function.f): this line waits until `create function f` ran */
    int waitline;         /* line of that `create function f` */
    int predeclare;       /* `create function f` named by connect inside an earlier function body:
                             f's variable exists (nil) from the top of the block */
    int preslot;
};

/* AST lives until exit, compiled once */
static void *anew(size_t n){ return lcalloc(n); }
static Expr *new_expr(EKind k,int line){ Expr *e=(Expr*)anew(sizeof(Expr)); e->k=k; e->line=line; return e; }
static void el_add(EList *l,Expr *e){
    if(l->n==l->cap){ l->cap=l->cap?l->cap*2:4; l->e=(Expr**)lrealloc(l->e,sizeof(Expr*)*(size_t)l->cap); }
    l->e[l->n++]=e;
}
static void fl_add(FieldList *l,Expr *k,Expr *v){
    if(l->n==l->cap){ l->cap=l->cap?l->cap*2:4;
        l->k=(Expr**)lrealloc(l->k,sizeof(Expr*)*(size_t)l->cap);
        l->v=(Expr**)lrealloc(l->v,sizeof(Expr*)*(size_t)l->cap); }
    l->k[l->n]=k; l->v[l->n]=v; l->n++;
}
static void blk_add(Block *b,Stat *s){
    if(b->n==b->cap){ b->cap=b->cap?b->cap*2:8; b->s=(Stat**)lrealloc(b->s,sizeof(Stat*)*(size_t)b->cap); }
    b->s[b->n++]=s;
}

/* 8. PARSER  (tokens -> AST) */

typedef struct { Lexer lx; int fndepth; int inkey; int strict;
    int cfdepth;        /* inside create.function( ... ): ')' closes the body */
    int condition_eq;   /* permit single '=' as equality in if/while conditions */
    Str *makename;      /* `make <name>`: this chunk is a lib part */
    int nstats;         /* statements parsed (kept for diagnostics) */
    int intop, topdone; /* inside the main chunk's top-level block */
    Str **getlist; int nget, getcap;   /* static `get` names (feeds `pack`) */
    int libs_on;        /* seen `import libs`: make/get/pack/command unlocked */
    int saw_nonlib;     /* seen anything but `import libs` (`make` placement) */
    /* connect(function.x()) / connect(preset.x()): names to check / hoist */
    Str **connfn; int *connfnline; int nconnfn, connfncap;
    Str **connpre; int *connpreline; int nconnpre, connprecap;
    Str **decfn; int ndecfn, decfncap;     /* every `create function` name seen */
    Str **decpre; int ndecpre, decprecap;  /* every `create preset` name seen */
    /* open blocks while parsing: which statement of each block we are in */
    struct { struct Block *b; int idx; int fnd; } bst[200]; int bdepth;
    struct ConnSite *sites; int nsites, sitecap;
} Parser;

/* one connect(function.f()) in the source, with the statement it sits in for every open block */
typedef struct ConnSite { Str *name; int line; int fnd; int depth;
    struct Block **blocks; int *idx; int *bfnd; } ConnSite;

static Block *parse_block(Parser *ps);
static void getlist_add(Parser *ps,Str *n);
static Expr  *parse_expr(Parser *ps);

static const char *tok2str(int t,char *buf);
static void perr(Parser *ps,const char *fmt,...){
    char b[512],m[600]; va_list ap;
    Lexer *lx=&ps->lx;
    int endline=lx->tpline;
    va_start(ap,fmt); vsnprintf(b,sizeof b,fmt,ap); va_end(ap);
    snprintf(m,sizeof m,"%s:%d: %s",ps->lx.source->s,ps->lx.tline,b);
    dg_begin(m,"syntax");
    dg_split_hint(b);
    for(int i=0;lx->tp&&i<lx->tlen;i++) if(lx->tp[i]=='\n') endline++;
    if(lx->tp&&lx->tline>=lx->tpline&&lx->tline<=endline){
        int len=lx->tlen; const char *nl=memchr(lx->tp,'\n',(size_t)(len>0?len:0));
        if(nl) len=(int)(nl-lx->tp);
        if(len<1) len=1;
        dg_set(&g_dg.main,lx->source->s,lx->tpline,dg_bytecol(lx->buf,lx->tp),len,"");
    } else dg_set(&g_dg.main,lx->source->s,lx->tline,0,0,"");
    if(lx->t==TK_EOF&&lx->tp&&lx->tline>=lx->tpline&&lx->tline<=endline){
        /* point just after the last code in the file, not at an empty last line */
        const char *e=lx->tp; int ln=lx->tpline;
        while(e>lx->buf&&(e[-1]==' '||e[-1]=='\t'||e[-1]=='\r'||e[-1]=='\n')){ if(e[-1]=='\n') ln--; e--; }
        if(e>lx->buf) dg_set(&g_dg.main,lx->source->s,ln,dg_bytecol(lx->buf,e),1,"");
        snprintf(g_dg.main.label,sizeof g_dg.main.label,"the file ends here");
    }
    {   /* "'X' expected near 'Y'" */
        const char *ex=strstr(b,"' expected");
        if(ex&&b[0]=='\''){
            char want[40]; int n=(int)(ex-b-1); if(n>39) n=39; memcpy(want,b+1,(size_t)n); want[n]=0;
            if(lx->t!=TK_EOF) snprintf(g_dg.main.label,sizeof g_dg.main.label,"expected '%s' before this",want);
            if(!strcmp(want,"end")&&lx->nopen>0){
                char kb[16]; int o=lx->nopen-1;
                const char *kw=tok2str(lx->open[o].tok,kb);
                g_dg.has2=1;
                dg_set(&g_dg.second,lx->source->s,lx->open[o].line,dg_bytecol(lx->buf,lx->open[o].at),(int)strlen(kw),"");
                snprintf(g_dg.second.label,sizeof g_dg.second.label,"this '%s' is never closed",kw);
                dg_help("add 'end' to close the '%s' that starts on line %d",kw,lx->open[o].line);
                if(lx->nopen>1) dg_note("%d blocks are still open here - every if / while / repeat / function needs its own 'end'",lx->nopen);
            } else if(!strcmp(want,"end"))
                dg_help("every if / while / repeat / function block ends with 'end'");
            else if(!strcmp(want,"then")||!strcmp(want,"do")){
                if(!strcmp(want,"then")) dg_help("an if needs 'then' after its condition: if score > 10 then");
                else dg_help("loops need 'do' after the header: while x < 10 do / repeat 5 do / repeat v in list do");
                if(lx->pe&&lx->peline<lx->tpline){       /* point at the end of the line it belongs on */
                    g_dg.has2=1; g_dg.second=g_dg.main;
                    snprintf(g_dg.second.label,sizeof g_dg.second.label,"the next line starts here");
                    dg_set(&g_dg.main,lx->source->s,lx->peline,dg_bytecol(lx->buf,lx->pe)+1,1,"");
                    snprintf(g_dg.main.label,sizeof g_dg.main.label,"'%s' is missing here",want);
                }
            }
            else if(!strcmp(want,")")) dg_help("a '(' earlier on this line is never closed, or a ',' is missing between arguments");
            else if(!strcmp(want,"]")) dg_help("a '[' is never closed, or a ',' is missing between items");
            else if(!strcmp(want,"}")) dg_help("a '{' is never closed, or a ',' is missing between entries");
            else if(!strcmp(want,"<eof>")){
                if(lx->t==TK_END){
                    snprintf(g_dg.main.label,sizeof g_dg.main.label,"this 'end' closes nothing");
                    dg_help("remove it, or check the blocks above: one of them already has its 'end'");
                } else dg_help("LUC expected the file to end here: a statement seems to be cut off or doubled");
            }
        } else if(!strncmp(b,"a name expected",15)){
            snprintf(g_dg.main.label,sizeof g_dg.main.label,"a name was expected here");
            if(lx->t>=TK_AND&&lx->t<TK_AND+NKW) dg_help("'%s' is a LUC keyword and cannot be used as a name - pick another name",kwnames[lx->t-TK_AND]);
        } else if(strstr(b,"unexpected symbol")){
            snprintf(g_dg.main.label,sizeof g_dg.main.label,"LUC did not expect this here");
            dg_help("look just before it: a missing operator, ',' or quote is the usual cause");
        }
    }
    if(strstr(b,"is Lua syntax")&&!g_dg.main.label[0]) snprintf(g_dg.main.label,sizeof g_dg.main.label,"this is Lua, not LUC");
    luc_throw(mkobj(LT_STR,str_fromc(m)));
}
static const char *tok2str(int t,char *buf){
    if(t<256){ buf[0]=(char)t; buf[1]=0; return buf; }
    switch(t){
        case TK_EOF:return "<eof>"; case TK_NAME:return "<name>";
        case TK_NUMBER:return "<number>"; case TK_STRING:return "<string>";
        case TK_CONCAT:return "+#"; case TK_DOTS:return "...";
        case TK_EQ:return "=="; case TK_NE:return "!=";
        case TK_LE:return "<="; case TK_GE:return ">=";
        case TK_ADDEQ:return "+="; case TK_SUBEQ:return "-=";
        case TK_MULEQ:return "*="; case TK_DIVEQ:return "/=";
        default: return kwnames[t-TK_AND];
    }
}
/* the current token as written (a name, number or quoted text), else its symbol */
static const char *tokdesc(Parser *ps,char *buf){
    Lexer *lx=&ps->lx;
    if((lx->t==TK_NAME||lx->t==TK_NUMBER||lx->t==TK_STRING)&&lx->tp&&lx->tlen>0){
        int n=lx->tlen; const char *nl=memchr(lx->tp,'\n',(size_t)n);
        if(nl) n=(int)(nl-lx->tp);
        if(n>24){ memcpy(buf,lx->tp,21); memcpy(buf+21,"...",4); }
        else { memcpy(buf,lx->tp,(size_t)n); buf[n]=0; }
        return buf;
    }
    return tok2str(lx->t,buf);
}
static void expect(Parser *ps,int t){
    char b1[8],b2[32];
    if(ps->lx.t!=t) perr(ps,"'%s' expected near '%s'",tok2str(t,b1),tokdesc(ps,b2));
    lx_next(&ps->lx);
}
static int opt(Parser *ps,int t){ if(ps->lx.t==t){ lx_next(&ps->lx); return 1; } return 0; }
static Str *expect_name(Parser *ps){
    char b[32];
    if(ps->lx.t!=TK_NAME) perr(ps,"a name expected near '%s'",tokdesc(ps,b));
    Str *s=ps->lx.str; lx_next(&ps->lx); return s;
}

/* After '.'/':' allow keywords, so t.create works */
static Str *expect_kwname(Parser *ps){
    char b[32];
    if(ps->lx.t==TK_NAME){ Str *s=ps->lx.str; lx_next(&ps->lx); return s; }
    if(ps->lx.t>=TK_AND && ps->lx.t<TK_AND+NKW){
        Str *s=str_fromc(kwnames[ps->lx.t-TK_AND]);
        lx_next(&ps->lx); return s;
    }
    perr(ps,"a name expected near '%s'",tokdesc(ps,b));
    return str_fromc("");
}

/* Type annotations: parsed, then discarded */
static void parse_type(Parser *ps){
    for(;;){
        if(ps->lx.t=='{'){                 /* {number}, {[string]:number} */
            int d=0;
            do{ if(ps->lx.t=='{')d++; else if(ps->lx.t=='}')d--; lx_next(&ps->lx); }while(d>0&&ps->lx.t!=TK_EOF);
        } else if(ps->lx.t=='('){          /* (number)->string */
            int d=0;
            do{ if(ps->lx.t=='(')d++; else if(ps->lx.t==')')d--; lx_next(&ps->lx); }while(d>0&&ps->lx.t!=TK_EOF);
        } else if(ps->lx.t==TK_NAME||ps->lx.t==TK_NIL||ps->lx.t==TK_FUNCTION){
            lx_next(&ps->lx);
            while(ps->lx.t=='.'){ lx_next(&ps->lx); expect_kwname(ps); }
        } else break;
        if(ps->lx.t=='?') lx_next(&ps->lx);
        if(ps->lx.t=='-'&&lx_peek(&ps->lx)=='>'){ lx_next(&ps->lx); lx_next(&ps->lx); continue; }
        if(ps->lx.t=='|'){ lx_next(&ps->lx); continue; }
        break;
    }
}
static void opt_type(Parser *ps){ if(ps->lx.t==':'){ lx_next(&ps->lx); parse_type(ps); } }

/* function body */
static FuncBody *parse_funcbody(Parser *ps,Str *name,int ismethod,int iscmd){
    FuncBody *fb=(FuncBody*)anew(sizeof(FuncBody));
    ps->fndepth++;
    fb->name=name; fb->line=ps->lx.tline; fb->is_command=iscmd;
    fb->params=(Str**)anew(sizeof(Str*)*64);
    if(ismethod) fb->params[fb->nparams++]=str_fromc("self");
    expect(ps,'(');
    if(ps->lx.t!=')'){
        do{
            if(ps->lx.t==TK_DOTS){ lx_next(&ps->lx); fb->isvararg=1; break; }
            if(fb->nparams>=60) perr(ps,"too many parameters");
            fb->params[fb->nparams++]=expect_name(ps);
            opt_type(ps);
        } while(opt(ps,','));
    }
    expect(ps,')');
    opt_type(ps);                       /* return type annotation */
    fb->body=parse_block(ps);
    expect(ps,TK_END);
    ps->fndepth--;
    return fb;
}

/* expressions */
static void parse_args(Parser *ps,Expr *call){
    if(ps->lx.t==TK_STRING){
        Expr *s=new_expr(E_STR,ps->lx.tline); s->str=ps->lx.str;
        lx_next(&ps->lx); el_add(&call->args,s); return;
    }
    if(ps->lx.t=='{'||ps->lx.t=='['){ el_add(&call->args,parse_expr(ps)); return; }
    expect(ps,'(');
    /* inside (...) a ':' is a method call again, even within t[...] or a dict key */
    { int ik=ps->inkey; ps->inkey=0;
      if(ps->lx.t!=')') do{ el_add(&call->args,parse_expr(ps)); }while(opt(ps,','));
      ps->inkey=ik; }
    expect(ps,')');
}

static void namelist_add(Str ***arr,int **lines,int *n,int *cap,Str *s,int line){
    if(*n>=*cap){
        *cap=*cap?*cap*2:16;
        *arr=(Str**)lrealloc(*arr,sizeof(Str*)*(size_t)*cap);
        if(lines) *lines=(int*)lrealloc(*lines,sizeof(int)*(size_t)*cap);
    }
    (*arr)[*n]=s; if(lines) (*lines)[*n]=line; (*n)++;
}
static int namelist_has(Str **arr,int n,Str *s){
    for(int i=0;i<n;i++) if(arr[i]->len==s->len&&!memcmp(arr[i]->s,s->s,(size_t)s->len)) return 1;
    return 0;
}
static void parse_args(Parser *ps,Expr *call);

/* connect(preset.name(...)) / connect(function.name(...)): use a preset or a function
   that is created further down the file. Presets always sit at the top of their block;
   functions named here are moved to the top of their block too (see comp_block). */
static Expr *parse_connect(Parser *ps,int line){
    int isfn = (ps->lx.t==TK_FUNCTION);
    lx_next(&ps->lx);                                   /* function / preset */
    if(ps->lx.t!='.') perr(ps,"connect(%s.name()) - expected '.' after '%s'",isfn?"function":"preset",isfn?"function":"preset");
    lx_next(&ps->lx);
    Str *n=expect_name(ps);
    if(ps->lx.t!='(')
        perr(ps,"connect(%s.%s()) - add () after the name",isfn?"function":"preset",n->s);
    Expr *call=new_expr(E_CALL,line);
    if(isfn){
        /* callee: (f or __connect_missing("f", line)) -> a clear error instead of "call nil" */
        Expr *fnm=new_expr(E_NAME,line); fnm->name=n;
        Expr *miss=new_expr(E_CALL,line); miss->a=new_expr(E_NAME,line); miss->a->name=str_fromc("__connect_missing");
        Expr *a1=new_expr(E_STR,line); a1->str=n; el_add(&miss->args,a1);
        Expr *a2=new_expr(E_NUM,line); a2->num=line; el_add(&miss->args,a2);
        Expr *orx=new_expr(E_OR,line); orx->a=fnm; orx->b=miss;
        call->a=orx;
        namelist_add(&ps->connfn,&ps->connfnline,&ps->nconnfn,&ps->connfncap,n,line);
        if(ps->nsites>=ps->sitecap){
            ps->sitecap=ps->sitecap?ps->sitecap*2:16;
            ps->sites=(ConnSite*)lrealloc(ps->sites,sizeof(ConnSite)*(size_t)ps->sitecap);
        }
        ConnSite *cs=&ps->sites[ps->nsites++];
        cs->name=n; cs->line=line; cs->fnd=ps->fndepth; cs->depth=ps->bdepth;
        cs->blocks=(struct Block**)anew(sizeof(struct Block*)*(size_t)(ps->bdepth+1));
        cs->idx=(int*)anew(sizeof(int)*(size_t)(ps->bdepth+1));
        cs->bfnd=(int*)anew(sizeof(int)*(size_t)(ps->bdepth+1));
        for(int i=0;i<ps->bdepth;i++){ cs->blocks[i]=ps->bst[i].b; cs->idx[i]=ps->bst[i].idx; cs->bfnd[i]=ps->bst[i].fnd; }
    }else{
        /* __presets is the registry filled by __preset (immune to a local named 'preset') */
        Expr *reg=new_expr(E_NAME,line); reg->name=str_fromc("__presets");
        Expr *ix=new_expr(E_INDEX,line); ix->a=reg; ix->b=new_expr(E_STR,line); ix->b->str=n;
        call->a=ix;
        namelist_add(&ps->connpre,&ps->connpreline,&ps->nconnpre,&ps->connprecap,n,line);
    }
    parse_args(ps,call);
    if(ps->lx.t==',') perr(ps,"connect() takes one %s call: connect(%s.%s())",isfn?"function":"preset",isfn?"function":"preset",n->s);
    expect(ps,')');
    return call;
}

static Expr *parse_primary(Parser *ps){
    int line=ps->lx.tline;
    if(ps->lx.t=='('){
        lx_next(&ps->lx);
        int ik=ps->inkey; ps->inkey=0;     /* t[(obj:m())] is a method call, not a slice */
        Expr *e=parse_expr(ps);
        ps->inkey=ik;
        expect(ps,')');
/* Parens truncate to one value */
        if(e->k==E_CALL||e->k==E_METHCALL||e->k==E_VARARG){
            Expr *p=new_expr(E_UN,line); p->op='('; p->a=e; return p;
        }
        return e;
    }
    if(ps->lx.t==TK_NAME){
        Str *nm=ps->lx.str;
        Expr *e=new_expr(E_NAME,line); e->name=nm; lx_next(&ps->lx);
        if(nm->len==7&&!memcmp(nm->s,"connect",7)&&ps->lx.t=='('){
            int nx=lx_peek(&ps->lx);
            if(nx==TK_FUNCTION||(nx==TK_NAME&&ps->lx.astr&&!strcmp(ps->lx.astr->s,"preset"))){
                lx_next(&ps->lx);                           /* ( */
                return parse_connect(ps,line);
            }
        }
        return e;
    }
    char b[32];
    perr(ps,"unexpected symbol near '%s'",tokdesc(ps,b));
    return NULL;
}

static Expr *parse_postfix(Parser *ps,Expr *e){
    for(;;){
        int line=ps->lx.tline;
        switch(ps->lx.t){
            case '.': {
                lx_next(&ps->lx);
                Str *n=expect_kwname(ps);
                Expr *ix=new_expr(E_INDEX,line);
                ix->a=e; ix->b=new_expr(E_STR,line); ix->b->str=n;
                e=ix; break; }
            case '[': {
                lx_next(&ps->lx);
                if(ps->lx.t==':'){                  /* t[:n] */
                    lx_next(&ps->lx);
                    Expr *sl=new_expr(E_SLICE,line); sl->a=e; sl->b=NULL;
                    ps->inkey=1;
                    if(ps->lx.t!=']') sl->c=parse_expr(ps);
                    ps->inkey=0;
                    expect(ps,']'); e=sl; break;
                }
                ps->inkey=1;
                Expr *k=parse_expr(ps);
                ps->inkey=0;
                if(ps->lx.t==':'){                  /* t[a:b] */
                    lx_next(&ps->lx);
                    Expr *sl=new_expr(E_SLICE,line); sl->a=e; sl->b=k;
                    ps->inkey=1;
                    if(ps->lx.t!=']') sl->c=parse_expr(ps);
                    ps->inkey=0;
                    expect(ps,']'); e=sl; break;
                }
                expect(ps,']');
                Expr *ix=new_expr(E_INDEX,line); ix->a=e; ix->b=k; e=ix; break; }
            case ':':
                if(ps->inkey) return e;       /* dict separator */
                /* ':' + newline starts libs block-call; same-line ':' stays method call */
                { int cl=ps->lx.tline; (void)lx_peek(&ps->lx);
                  if(ps->lx.atline!=cl) return e; }
                lx_next(&ps->lx);             /* obj:method(args), self passed implicitly */
                {
                    Str *n=expect_kwname(ps);
                    Expr *c=new_expr(E_METHCALL,line);
                    c->a=e; c->name=n;
                    parse_args(ps,c);
                    e=c; break;
                }
            case '(': case TK_STRING: case '{': {
                Expr *c=new_expr(E_CALL,line); c->a=e;
                parse_args(ps,c); e=c; break; }
            default: return e;
        }
    }
}

static Expr *parse_suffixed(Parser *ps){
    return parse_postfix(ps,parse_primary(ps));
}

/* Dict: {key: value}; keys are exprs, {} is empty */
static Expr *parse_table(Parser *ps){
    int line=ps->lx.tline;
    Expr *e=new_expr(E_TABLE,line);
    expect(ps,'{');
    while(ps->lx.t!='}'){
        ps->inkey=1;                        /* ':' after dict key is a separator */
        Expr *k=parse_expr(ps);
        ps->inkey=0;
        if(ps->strict && k->k==E_NAME)
            perr(ps,"strict: dict keys must be quoted - use {\"key\": value}, got {%s: ...}",
                 k->name?k->name->s:"?");
        if(ps->lx.t!=':')
            perr(ps,"':' expected - LUC dicts use {key: value}, lists use [a, b, c]");
        lx_next(&ps->lx);
        fl_add(&e->fields,k,parse_expr(ps));
        if(!opt(ps,',') && !opt(ps,';')) break;
    }
    ps->inkey=0;
    expect(ps,'}');
    return e;
}
static Expr *parse_list(Parser *ps){
    int line=ps->lx.tline;
    Expr *e=new_expr(E_LIST,line);
    expect(ps,'[');
    while(ps->lx.t!=']'){
        fl_add(&e->fields,NULL,parse_expr(ps));
        if(!opt(ps,',')) break;
    }
    expect(ps,']');
    return e;
}

static Expr *parse_simple(Parser *ps){
    int line=ps->lx.tline;
    Expr *e;
    switch(ps->lx.t){
        case TK_NIL:    e=new_expr(E_NIL,line);   lx_next(&ps->lx); return e;
        case TK_TRUE:   e=new_expr(E_TRUE,line);  lx_next(&ps->lx); return e;
        case TK_FALSE:  e=new_expr(E_FALSE,line); lx_next(&ps->lx); return e;
        case TK_NUMBER: {
            e=new_expr(E_NUM,line); e->num=ps->lx.num; lx_next(&ps->lx);
            return parse_postfix(ps,e);
        }
        case TK_DOTS:   e=new_expr(E_VARARG,line); lx_next(&ps->lx); return e;
        case '{':       return parse_postfix(ps,parse_table(ps));
        case '[':       return parse_postfix(ps,parse_list(ps));
        case TK_FUNCTION: {
            lx_next(&ps->lx);
            e=new_expr(E_FUNC,line); e->fb=parse_funcbody(ps,NULL,0,0);
            return parse_postfix(ps,e); }
        case TK_CREATE: {
            /* create.function( statements ) : a function written in place.
               Its arguments, if any, are in '...'. */
            char b[8];
            if(lx_peek(&ps->lx)!='.')
                perr(ps,"'create' makes a variable and starts a line; in an expression write create.function( ... )");
            lx_next(&ps->lx); lx_next(&ps->lx);                 /* create . */
            if(ps->lx.t!=TK_FUNCTION)
                perr(ps,"create.%s is not a thing - did you mean create.function( ... )?",
                     ps->lx.t==TK_NAME?ps->lx.str->s:tok2str(ps->lx.t,b));
            lx_next(&ps->lx);
            if(ps->lx.t!='(') perr(ps,"create.function needs '(' - create.function( your code )");
            lx_next(&ps->lx);
            FuncBody *fb=(FuncBody*)anew(sizeof(FuncBody));
            fb->name=NULL; fb->line=line; fb->is_command=0; fb->isvararg=1;
            fb->params=(Str**)anew(sizeof(Str*)*4);
            int ik=ps->inkey; ps->inkey=0;
            ps->fndepth++; ps->cfdepth++;
            fb->body=parse_block(ps);
            if(ps->lx.t!=')')
                perr(ps,"create.function( from line %d is missing its ')' (found '%s')",line,tok2str(ps->lx.t,b));
            lx_next(&ps->lx);
            ps->cfdepth--; ps->fndepth--;
            ps->inkey=ik;
            e=new_expr(E_FUNC,line); e->fb=fb;
            return parse_postfix(ps,e); }
        case TK_STRING: {
            e=new_expr(E_STR,line); e->str=ps->lx.str; lx_next(&ps->lx);
            return parse_postfix(ps,e); }
        default: return parse_suffixed(ps);
    }
}

/* Operator priority (left, right) */
typedef struct { unsigned char left,right; } Prio;
static int getbinop(int t){
    switch(t){
        case '+': case '-': case '*': case '/': case '%': case '^':
        case TK_CONCAT: case TK_EQ: case TK_NE: case '<': case '>':
        case TK_LE: case TK_GE: case TK_AND: case TK_OR: case TK_IN: return t;
        default: return 0;
    }
}
static Prio binprio(int op){
    Prio p;
    switch(op){
        case TK_OR:  p.left=1;p.right=1; break;
        case TK_AND: p.left=2;p.right=2; break;
        case '<': case '>': case TK_LE: case TK_GE: case TK_NE: case TK_EQ:
        case TK_IN:  p.left=3;p.right=3; break;
        case TK_CONCAT: p.left=9;p.right=8; break;      /* right assoc */
        case '+': case '-': p.left=10;p.right=10; break;
        case '*': case '/': case '%': p.left=11;p.right=11; break;
        case '^': p.left=14;p.right=13; break;          /* right assoc */
        default: p.left=0;p.right=0;
    }
    return p;
}
#define UNARY_PRIO 12

static Expr *parse_subexpr(Parser *ps,int limit){
    Expr *e; int line=ps->lx.tline;
    if(ps->lx.t==TK_NOT||ps->lx.t=='-'||ps->lx.t=='#'){
        int op=ps->lx.t; lx_next(&ps->lx);
        Expr *sub=parse_subexpr(ps,UNARY_PRIO);
        if(op=='-'&&sub->k==E_NUM){ sub->num=-sub->num; e=sub; }
        else { e=new_expr(E_UN,line); e->op=op; e->a=sub; }
    } else e=parse_simple(ps);

    for(;;){
        int op=getbinop(ps->lx.t);
        if(!op && ps->condition_eq && ps->lx.t=='=') op=TK_EQ;
        int notin=0;
        if(!op && ps->lx.t==TK_NOT && lx_peek(&ps->lx)==TK_IN) notin=1;
        if(!op && !notin) break;
        Prio pr; pr.left=3; pr.right=3;
        if(!notin){ pr=binprio(op); if(pr.left<=limit) break; }
        int l2=ps->lx.tline;
        lx_next(&ps->lx);
        if(notin) lx_next(&ps->lx);
        Expr *rhs=parse_subexpr(ps,notin?3:pr.right);
        if(notin){
            Expr *in=new_expr(E_BIN,l2); in->op=TK_IN; in->a=e; in->b=rhs;
            e=new_expr(E_UN,l2); e->op=TK_NOT; e->a=in;
        } else {
            Expr *b=new_expr(op==TK_AND?E_AND:(op==TK_OR?E_OR:E_BIN),l2);
            b->op=op; b->a=e; b->b=rhs;
            e=b;
        }
    }
    return e;
}
static Expr *parse_expr(Parser *ps){ return parse_subexpr(ps,0); }
static Expr *parse_condition(Parser *ps){
    int saved=ps->condition_eq;
    ps->condition_eq=1;
    Expr *e=parse_expr(ps);
    ps->condition_eq=saved;
    return e;
}

/* statements */
static Stat *new_stat(SKind k,int line){ Stat *s=(Stat*)anew(sizeof(Stat)); s->k=k; s->line=line; return s; }

static void clause_add(Stat *s,Expr *c,Block *b){
    if(s->clauses.n==s->clauses.cap){
        s->clauses.cap=s->clauses.cap?s->clauses.cap*2:4;
        s->clauses.cond=(Expr**)lrealloc(s->clauses.cond,sizeof(Expr*)*(size_t)s->clauses.cap);
        s->clauses.blk =(Block**)lrealloc(s->clauses.blk ,sizeof(Block*)*(size_t)s->clauses.cap);
    }
    s->clauses.cond[s->clauses.n]=c; s->clauses.blk[s->clauses.n]=b; s->clauses.n++;
}

static int block_follow(int t){
    return t==TK_EOF||t==TK_END||t==TK_ELSE||t==TK_ELSEIF;
}
/* block end for this parser: also ')' while inside create.function( ... ) */
#define BLK_END(ps) (block_follow((ps)->lx.t)||((ps)->lx.t==')'&&(ps)->cfdepth>0))

/* Shared fn/command def; iscmd=1 bans direct return (see S_RETURN) */
static Stat *parse_named_func(Parser *ps,int line,int iscmd){
    if(iscmd && !ps->libs_on)
        perr(ps,"'command' needs 'import libs' first (commands live in the libs system)");
    lx_next(&ps->lx);
    Str *n=expect_name(ps);
    Expr *target=new_expr(E_NAME,line); target->name=n;
    int ismethod=0;
    Str *last=n;
    while(ps->lx.t=='.'){
        lx_next(&ps->lx);
        Str *f=expect_kwname(ps);
        Expr *ix=new_expr(E_INDEX,line);
        ix->a=target; ix->b=new_expr(E_STR,line); ix->b->str=f;
        target=ix; last=f;
    }
    if(ps->lx.t==':'){                  /* command obj.name(args): self is implicit */
        lx_next(&ps->lx);
        Str *f=expect_kwname(ps);
        Expr *ix=new_expr(E_INDEX,line);
        ix->a=target; ix->b=new_expr(E_STR,line); ix->b->str=f;
        target=ix; last=f;
        ismethod=1;
    }
    if(ps->strict && target->k==E_NAME){
        if(iscmd)
            perr(ps,"strict: declare commands with 'create command %s()' - bare 'command %s()' creates a global",
                 n?n->s:"?", n?n->s:"?");
        perr(ps,"strict: declare functions with 'create function %s()' - bare 'function %s()' creates a global",
             n?n->s:"?", n?n->s:"?");
    }
    Stat *s=new_stat(S_ASSIGN,line);
    el_add(&s->lhs,target);
    Expr *fe=new_expr(E_FUNC,line);
    fe->fb=parse_funcbody(ps,last,ismethod,iscmd);
    el_add(&s->rhs,fe);
    return s;
}

/* Tokens starting an expr (bare calls: `print x`) */
static int tok_starts_expr(int t){
    return t==TK_NAME||t==TK_NUMBER||t==TK_STRING||t==TK_NIL||t==TK_TRUE||t==TK_FALSE||
           t==TK_FUNCTION||t==TK_DOTS||t==TK_NOT||t=='('||t=='{'||t=='['||t=='-';
}

/* Bare call: `name args` on one line is name(args); was syntax error */
static Expr *maybe_bare_call(Parser *ps,Expr *e,int line){
    if(e->k==E_NAME && ps->lx.tline==line && tok_starts_expr(ps->lx.t)){
        Expr *c=new_expr(E_CALL,line); c->a=e;
        do{ el_add(&c->args,parse_expr(ps)); }while(opt(ps,','));
        if(opt(ps,';')){}
        else if(ps->lx.t!=TK_DO && ps->lx.t!=':' && ps->lx.tline==line && !BLK_END(ps) && ps->lx.t!=TK_EOF)
            perr(ps,"unexpected text after arguments (one statement per line)");
        return c;
    }
    return e;
}

/* Libs block-call: `name:` + body + `end` is `name() do body end`; needs `import libs` */
static Expr *maybe_colon_block(Parser *ps,Expr *e,int line){
    if(ps->lx.t!=':') return e;
    if(e->k!=E_NAME && e->k!=E_INDEX && e->k!=E_CALL && e->k!=E_METHCALL)
        perr(ps,"unexpected ':' (dict literals use {key: value}, methods use obj:method(args))");
    if(!ps->libs_on)
        perr(ps,"':' blocks need 'import libs' first (block-calls live in the libs system)");
    lx_next(&ps->lx);
    FuncBody *fb=(FuncBody*)anew(sizeof(FuncBody));
    ps->fndepth++;
    fb->name=NULL; fb->line=ps->lx.tline;
    fb->params=(Str**)anew(sizeof(Str*)*64);
    fb->body=parse_block(ps);
    expect(ps,TK_END);
    ps->fndepth--;
    Expr *fn=new_expr(E_FUNC,fb->line); fn->fb=fb;
    if(e->k==E_CALL || e->k==E_METHCALL){ el_add(&e->args,fn); return e; }
    Expr *c=new_expr(E_CALL,line); c->a=e;
    el_add(&c->args,fn);
    return c;
}

/* Trailing-do: f(x) do end is f(x, function() end); same line only */
static Expr *maybe_trailing_do(Parser *ps,Expr *e){
    if((e->k==E_CALL||e->k==E_METHCALL) && ps->lx.t==TK_DO && ps->lx.tline==e->line){
        int bl=ps->lx.tline;
        lx_next(&ps->lx);
        FuncBody *fb=(FuncBody*)anew(sizeof(FuncBody));
        ps->fndepth++;
        fb->name=NULL; fb->line=bl;
        fb->params=(Str**)anew(sizeof(Str*)*64);
        fb->body=parse_block(ps);
        expect(ps,TK_END);
        ps->fndepth--;
        Expr *fn=new_expr(E_FUNC,bl); fn->fb=fb;
        el_add(&e->args,fn);
    }
    return e;
}

/* Repeat alias: `repeat 1("i"),10 do` is `repeat 1,10 as i do`; number-call only, so safe */
static Str *repeat_alias(Parser *ps,Expr *e,Expr **base){
    *base=e;
    Expr *num=NULL;
    if(e->k==E_CALL && e->args.n==1 && e->args.e[0]->k==E_STR && e->a->k==E_NUM)
        num=e->a;                       /* 1("i"): postfix made a call */
    else if(e->k==E_NUM && ps->lx.t=='(')
        num=e;                          /* -1("i"): unary fold left '(' behind */
    else return NULL;
    Str *al=NULL;
    if(num==e){
        lx_next(&ps->lx);
        if(ps->lx.t!=TK_STRING)
            perr(ps,"repeat index must be a quoted name - use repeat 1(\"i\"), 10 do");
        al=ps->lx.str; lx_next(&ps->lx);
        expect(ps,')');
    } else al=e->args.e[0]->str;
    /* Alias is a loop var, so must be a plain name */
    { const char *s=al->s; int n=al->len, ok=n>0 && (isalpha((unsigned char)s[0])||s[0]=='_');
      for(int i=1;ok && i<n;i++) ok=isalnum((unsigned char)s[i])||s[i]=='_';
      if(!ok) perr(ps,"repeat index must be a plain name, got \"%s\"", al->s); }
    *base=num;
    return al;
}

/* ---- create preset NAME() ... end -------------------------------------------------
   A named block of "key: value" lines. No code runs inside: each line is read as text.
   Values: "quoted" text keeps spaces/commas exactly; true/false become booleans; plain
   decimal numbers become numbers; everything else (0x00ff00, Shop 1/2, #fff) is text.
   One trailing comma is ignored. Blank lines and -- comments are skipped.
   Compiles to:  create NAME = __preset("NAME", [k1, v1, k2, v2, ...])                 */
static Expr *preset_value(Parser *ps,const char *s,const char *e,int line){
    Expr *x;
    if(e-s>=2 && (s[0]=='"'||s[0]=='\'') && e[-1]==s[0]){
        char q=s[0]; size_t n=0; char *b=(char*)lmalloc((size_t)(e-s)+1);
        const char *p=s+1;
        while(p<e-1){
            if(*p=='\\' && p+1<e-1){
                p++;
                switch(*p){ case 'n': b[n++]='\n'; break; case 't': b[n++]='\t'; break;
                            case 'r': b[n++]='\r'; break; default: b[n++]=*p; break; }
                p++; continue;
            }
            if(*p==q){ free(b); ps->lx.tline=line; perr(ps,"unescaped %c inside a quoted preset value (use \\%c)",q,q); }
            b[n++]=*p++;
        }
        x=new_expr(E_STR,line); x->str=str_new(b,(int)n); free(b);
        return x;
    }
    if(e>s && e[-1]==','){ e--; while(e>s&&(e[-1]==' '||e[-1]=='\t')) e--; }
    size_t len=(size_t)(e-s);
    if(len==4&&!memcmp(s,"true",4)) return new_expr(E_TRUE,line);
    if(len==5&&!memcmp(s,"false",5)) return new_expr(E_FALSE,line);
    if(len>0 && len<64){
        const char *d=s; if(*d=='-'||*d=='+') d++;
        int hex=(d+1<e && d[0]=='0' && (d[1]=='x'||d[1]=='X'));
        if(!hex && d<e && ((*d>='0'&&*d<='9')||(*d=='.'&&d+1<e&&d[1]>='0'&&d[1]<='9'))){
            char tmp[64]; char *end; memcpy(tmp,s,len); tmp[len]=0;
            double v=strtod(tmp,&end);
            if(*end==0){ x=new_expr(E_NUM,line); x->num=v; return x; }
        }
    }
    x=new_expr(E_STR,line); x->str=str_new(s,(int)len);
    return x;
}

static Stat *parse_preset(Parser *ps,Str *name,int line){
    Lexer *lx=&ps->lx;
    if(lx->t!='(') perr(ps,"expected '()' after 'create preset %s'",name->s);
    lx_next(lx);
    if(lx->t!=')') perr(ps,"a preset has no parameters: write create preset %s()",name->s);
    if(lx->has_ahead) perr(ps,"internal: preset reader out of sync");
    const char *p=lx->p;
    int ln=lx->line;
    while(p<lx->end&&(*p==' '||*p=='\t'||*p=='\r')) p++;
    if(p<lx->end&&*p!='\n'&&!(*p=='-'&&p+1<lx->end&&p[1]=='-'))
        perr(ps,"put the lines of preset %s below 'create preset %s()', one 'key: value' per line",name->s,name->s);
    while(p<lx->end&&*p!='\n') p++;
    Expr *lst=new_expr(E_LIST,line);
    int found=0, nkeys=0;
    while(p<lx->end){
        p++; ln++;                                   /* past the '\n' */
        const char *s=p; while(p<lx->end&&*p!='\n') p++;
        const char *e=p;
        while(s<e&&(*s==' '||*s=='\t')) s++;
        while(e>s&&(e[-1]==' '||e[-1]=='\t'||e[-1]=='\r')) e--;
        if(s==e) continue;
        if(e-s>=2&&s[0]=='-'&&s[1]=='-') continue;
        if(e-s>=3&&!memcmp(s,"end",3)&&(e-s==3||s[3]==' '||s[3]=='\t'||(s[3]=='-'&&e-s>4&&s[4]=='-'))){
            found=1; lx->p=s+3; lx->line=ln; break;
        }
        /* key: up to the first ':' (a "quoted key" may contain ':') */
        const char *ks=s,*ke,*c;
        if(*s=='"'||*s=='\''){
            const char *q=s+1; while(q<e&&*q!=*s) q++;
            if(q>=e){ lx->tline=ln; perr(ps,"preset %s: unclosed quote in key",name->s); }
            ks=s+1; ke=q; c=q+1; while(c<e&&(*c==' '||*c=='\t')) c++;
            if(c>=e||*c!=':'){ lx->tline=ln; perr(ps,"preset %s: expected 'key: value'",name->s); }
        }else{
            c=s; while(c<e&&*c!=':') c++;
            if(c>=e){ lx->tline=ln; perr(ps,"preset %s: expected 'key: value' (no ':' on this line)",name->s); }
            ke=c; while(ke>ks&&(ke[-1]==' '||ke[-1]=='\t')) ke--;
        }
        if(ke==ks){ lx->tline=ln; perr(ps,"preset %s: missing key before ':'",name->s); }
        const char *vs=c+1; while(vs<e&&(*vs==' '||*vs=='\t')) vs++;
        Expr *k=new_expr(E_STR,ln); k->str=str_new(ks,(int)(ke-ks));
        fl_add(&lst->fields,NULL,k);
        fl_add(&lst->fields,NULL,preset_value(ps,vs,e,ln));
        nkeys++;
    }
    if(!found){ lx->tline=line; perr(ps,"preset %s has no 'end'",name->s); }
    (void)nkeys;
    lx_next(lx);                                     /* token after 'end' */
    Stat *st=new_stat(S_LOCAL,line);
    st->names=(Str**)anew(sizeof(Str*)); st->names[0]=name; st->nnames=1;
    Expr *fn=new_expr(E_NAME,line); fn->name=str_fromc("__preset");
    Expr *an=new_expr(E_STR,line); an->str=name;
    Expr *call=new_expr(E_CALL,line); call->a=fn;
    el_add(&call->args,an); el_add(&call->args,lst);
    el_add(&st->rhs,call);
    st->is_preset=1;
    namelist_add(&ps->decpre,NULL,&ps->ndecpre,&ps->decprecap,name,line);
    return st;
}

static Stat *parse_statement(Parser *ps){
    int line=ps->lx.tline;
    switch(ps->lx.t){
        case ';': lx_next(&ps->lx); return NULL;

        case TK_IF: {
            Stat *s=new_stat(S_IF,line);
            lx_next(&ps->lx);
            Expr *c=parse_condition(ps); expect(ps,TK_THEN);
            clause_add(s,c,parse_block(ps));
            while(ps->lx.t==TK_ELSEIF){
                lx_next(&ps->lx);
                Expr *c2=parse_condition(ps); expect(ps,TK_THEN);
                clause_add(s,c2,parse_block(ps));
            }
            if(opt(ps,TK_ELSE)) s->elseblk=parse_block(ps);
            expect(ps,TK_END);
            return s; }

        case TK_WHILE: {
            Stat *s=new_stat(S_WHILE,line);
            lx_next(&ps->lx);
            s->e1=parse_condition(ps); expect(ps,TK_DO);
            s->body=parse_block(ps); expect(ps,TK_END);
            return s; }

        case TK_DO: {
            Stat *s=new_stat(S_DO,line);
            lx_next(&ps->lx);
            s->body=parse_block(ps); expect(ps,TK_END);
            return s; }

        case TK_FOR:
            perr(ps,"'for' is Lua syntax - LUC loops with 'repeat'");
            return NULL;

        case TK_UNTIL:
            perr(ps,"'until' is Lua do-while syntax - LUC removed it, use 'while'");
            return NULL;

        case TK_REPEAT: {
/* repeat count | step,end | step,start,end */
            Stat *s=NULL;
            Str *al=NULL;
            lx_next(&ps->lx);
            Expr *e1=parse_subexpr(ps,3);
            if(ps->lx.t==TK_IN){
                if(e1->k!=E_NAME) perr(ps,"loop variable must be a plain name");
                s=new_stat(S_ITER,line);
                s->names=(Str**)anew(sizeof(Str*)*8);
                s->names[s->nnames++]=e1->name;
                while(opt(ps,',')){
                    if(s->nnames>=2) perr(ps,"too many loop variables (max 2)");
                    Expr *n2=parse_subexpr(ps,3);
                    if(n2->k!=E_NAME) perr(ps,"loop variable must be a plain name");
                    s->names[s->nnames++]=n2->name;
                }
                expect(ps,TK_IN);
                s->e1=parse_expr(ps);
            } else if(ps->lx.t==','){
                lx_next(&ps->lx);
                Expr *e2=parse_subexpr(ps,3);
                if(ps->lx.t==TK_IN){
                    if(e1->k!=E_NAME||e2->k!=E_NAME) perr(ps,"loop variables must be plain names");
                    s=new_stat(S_ITER,line);
                    s->names=(Str**)anew(sizeof(Str*)*8);
                    s->names[s->nnames++]=e1->name;
                    s->names[s->nnames++]=e2->name;
                    expect(ps,TK_IN);
                    s->e1=parse_expr(ps);
                } else {
                    s=new_stat(S_RANGE,line);
                    Expr *step; al=repeat_alias(ps,e1,&step);
                    s->e1=step;
                    if(opt(ps,',')){
                        s->e3=e2;
                        s->e2=parse_subexpr(ps,3);
                    } else {
                        s->e2=e2;
                        if(step->k==E_NUM && step->num<0){
                            /* Keep the two-argument countdown form ending at zero. */
                            s->e3=e2;
                            s->e2=new_expr(E_NUM,line);
                            s->e2->num=-1;
                        }else{
                            s->e3=new_expr(E_NUM,line);
                            s->e3->num=0;
                        }
                    }
                }
            } else {
                s=new_stat(S_RANGE,line);
                Expr *count; al=repeat_alias(ps,e1,&count);
                s->e1=new_expr(E_NUM,line); s->e1->num=1;
                s->e2=count;
                s->e3=new_expr(E_NUM,line); s->e3->num=0;
            }
            if(s->k==S_RANGE){
                if(opt(ps,TK_AS)){
                    if(al) perr(ps,"repeat index is already named \"%s\" - drop 'as ...'",al->s);
                    s->names=(Str**)anew(sizeof(Str*)); s->names[0]=expect_name(ps); s->nnames=1;
                }else if(al){
                    s->names=(Str**)anew(sizeof(Str*)); s->names[0]=al; s->nnames=1;
                }
                if(!s->nnames){
                    s->names=(Str**)anew(sizeof(Str*)); s->names[0]=str_fromc("i"); s->nnames=1;
                }
            }
            expect(ps,TK_DO);
            s->body=parse_block(ps);
            expect(ps,TK_END);
            return s; }

        case TK_FUNCTION: {
            return parse_named_func(ps,line,0); }

        case TK_COMMAND: {
            return parse_named_func(ps,line,1); }

        case TK_RUN: {
            lx_next(&ps->lx);
            Expr *e=parse_suffixed(ps);
            e=maybe_bare_call(ps,e,line);
            e=maybe_colon_block(ps,e,line);
            if(e->k!=E_CALL&&e->k!=E_METHCALL)
                perr(ps,"'run' must be followed by a call - use run name(args) or run name args");
            e=maybe_trailing_do(ps,e);
            Stat *s=new_stat(S_CALL,line); s->e1=e;
            return s; }

        case TK_CREATE: {
            if(lx_peek(&ps->lx)=='.'){                    /* create.function( ... )() on its own */
                Expr *e=parse_simple(ps);
                if(e->k!=E_CALL&&e->k!=E_METHCALL)
                    perr(ps,"create.function( ... ) on its own line does nothing - keep it: create f = create.function( ... ), or pass it: bot.allowed(\"general\", create.function( ... ))");
                Stat *s=new_stat(S_CALL,line); s->e1=e;
                return s;
            }
            lx_next(&ps->lx);
            /* create preset NAME() ... end  ('preset' is only special right here) */
            if(ps->lx.t==TK_NAME&&ps->lx.str&&!strcmp(ps->lx.str->s,"preset")&&lx_peek(&ps->lx)==TK_NAME){
                lx_next(&ps->lx);
                Str *pn=expect_name(ps);
                return parse_preset(ps,pn,line);
            }
            if(opt(ps,TK_FUNCTION)){
                Stat *s=new_stat(S_LOCALFUNC,line);
                Str *n=expect_name(ps);
                namelist_add(&ps->decfn,NULL,&ps->ndecfn,&ps->decfncap,n,line);
                s->names=(Str**)anew(sizeof(Str*)); s->names[0]=n; s->nnames=1;
                s->fb=parse_funcbody(ps,n,0,0);
                return s;
            }
            if(opt(ps,TK_COMMAND)){
                if(!ps->libs_on)
                    perr(ps,"'command' needs 'import libs' first (commands live in the libs system)");
                Stat *s=new_stat(S_LOCALFUNC,line);
                Str *n=expect_name(ps);
                s->names=(Str**)anew(sizeof(Str*)); s->names[0]=n; s->nnames=1;
                s->fb=parse_funcbody(ps,n,0,1);
                return s;
            }
            Stat *s=new_stat(S_LOCAL,line);
            s->names=(Str**)anew(sizeof(Str*)*64);
            do{
                if(s->nnames>=60) perr(ps,"too many local variables");
                s->names[s->nnames++]=expect_name(ps);
                opt_type(ps);
            }while(opt(ps,','));
            if(opt(ps,'='))
                do{ el_add(&s->rhs,parse_expr(ps)); }while(opt(ps,','));
            return s; }

        case TK_MAKE: {
/* make <name>: lib part; needs `import libs` first, top-level creates auto-exported */
            if(ps->fndepth>0) perr(ps,"'make' must be a top-level statement");
            if(!ps->libs_on) perr(ps,"'make' needs 'import libs' first (lib parts live in the libs system)");
            if(ps->saw_nonlib) perr(ps,"'make' must come before any code (only 'import libs' may precede it)");
            lx_next(&ps->lx);
            if(ps->makename) perr(ps,"duplicate 'make' (already 'make %s')", ps->makename->s);
            ps->makename=expect_name(ps);
            return NULL; }

        case TK_GET: {
/* get a, b: load lib parts by MAKE name; recorded for later `pack` */
            if(!ps->libs_on) perr(ps,"'get' needs 'import libs' first");
            lx_next(&ps->lx);
            Stat *s=new_stat(S_LOCAL,line);
            s->names=(Str**)anew(sizeof(Str*)*64);
            do{
                if(s->nnames>=60) perr(ps,"too many names in 'get'");
                Str *n=expect_name(ps);
                s->names[s->nnames++]=n;
                if(ps->fndepth==0) getlist_add(ps,n);
                Expr *fn=new_expr(E_NAME,line); fn->name=str_fromc("__get");
                Expr *an=new_expr(E_STR,line); an->str=n;
                Expr *c=new_expr(E_CALL,line); c->a=fn; el_add(&c->args,an);
                el_add(&s->rhs,c);
            }while(opt(ps,','));
            return s; }

        case TK_PACK: {
/* pack <lib>: bundle `get` parts into <lib>.luic */
            if(!ps->libs_on) perr(ps,"'pack' needs 'import libs' first");
            lx_next(&ps->lx);
            Str *lib=expect_name(ps);
            if(ps->nget==0)
                perr(ps,"'pack %s' needs at least one 'get' first (get a, b then pack %s)",
                     lib->s, lib->s);
            Expr *fn=new_expr(E_NAME,line); fn->name=str_fromc("__pack");
            Expr *an=new_expr(E_STR,line); an->str=lib;
            Expr *lst=new_expr(E_LIST,line);
            for(int i=0;i<ps->nget;i++){
                Expr *e=new_expr(E_STR,line); e->str=ps->getlist[i];
                fl_add(&lst->fields,NULL,e);
            }
            Expr *c=new_expr(E_CALL,line); c->a=fn;
            el_add(&c->args,an); el_add(&c->args,lst);
            Stat *s=new_stat(S_CALL,line); s->e1=c;
            return s; }

        case TK_IMPORT: {
/* import a, a.b, or a.b/c: paths bind their final name unless aliased. */
            lx_next(&ps->lx);
            Str *bnames[64]; Str *balias[64]; Expr *imports[64];
            int nn=0, has_alias=0, has_path=0;
            do{
                if(nn>=64) perr(ps,"too many import names");
                Str *root=expect_name(ps);
                Str *parts[32]; int nparts=0;
                while(opt(ps,'.')){
                    if(nparts>=31) perr(ps,"import path is too long");
                    parts[nparts++]=expect_name(ps);
                }
                if(opt(ps,'/')){
                    if(nparts>=32) perr(ps,"import path is too long");
                    parts[nparts++]=expect_name(ps);
                }
                Str *alias=nparts?parts[nparts-1]:root;
                if(opt(ps,'(')){
                    if(ps->lx.t!=TK_STRING)
                        perr(ps,"expected an alias string after the import path");
                    alias=ps->lx.str;
                    lx_next(&ps->lx);
                    expect(ps,')');
                    has_alias=1;
                }
                bnames[nn]=root; balias[nn]=alias;
                if(nparts) has_path=1;
                Expr *fn=new_expr(E_NAME,line); fn->name=str_fromc("__import");
                Expr *arg=new_expr(E_STR,line); arg->str=root;
                Expr *value=new_expr(E_CALL,line); value->a=fn; el_add(&value->args,arg);
                for(int p=0;p<nparts;p++){
                    Expr *key=new_expr(E_STR,line); key->str=parts[p];
                    Expr *index=new_expr(E_INDEX,line); index->a=value; index->b=key;
                    value=index;
                }
                imports[nn]=value;
                nn++;
            }while(opt(ps,','));
            if(ps->lx.t==TK_NAME && ps->lx.tline==line &&
               ps->lx.str->len==4 && !memcmp(ps->lx.str->s,"from",4)){
                if(!ps->libs_on)
                    perr(ps,"'import ... from ...' needs 'import libs' first");
                if(has_path)
                    perr(ps,"qualified imports cannot use 'from'");
                if(has_alias)
                    perr(ps,"from-imports take no aliases - use import a, b from lib");
                lx_next(&ps->lx);
                char libbuf[512]; int lp=0;
                for(;;){
                    Str *seg=expect_name(ps);
                    int w=snprintf(libbuf+lp,sizeof libbuf-(size_t)lp,
                                   "%s%s",lp?".":"",seg->s);
                    if(w<0||w>=(int)(sizeof libbuf-(size_t)lp))
                        perr(ps,"lib name too long");
                    lp+=w;
                    if(!opt(ps,'.')) break;
                }
                Str *lib=str_fromc(libbuf);
                /* Single S_LOCAL: do-block locals would die at `end` */
                Stat *fs=new_stat(S_LOCAL,line);
                fs->names=(Str**)anew(sizeof(Str*)*64);
                for(int i=0;i<nn;i++){
                    if(fs->nnames>=60) perr(ps,"too many import names");
                    fs->names[fs->nnames++]=bnames[i];
                    Expr *fn=new_expr(E_NAME,line); fn->name=str_fromc("__import_from");
                    Expr *a1=new_expr(E_STR,line); a1->str=lib;
                    Expr *a2=new_expr(E_STR,line); a2->str=bnames[i];
                    Expr *call=new_expr(E_CALL,line); call->a=fn;
                    el_add(&call->args,a1); el_add(&call->args,a2);
                    el_add(&fs->rhs,call);
                }
                return fs;
            }
            Stat *s=new_stat(S_DO,line);
            s->body=(Block*)anew(sizeof(Block));
            for(int i=0;i<nn;i++){
                if(!strcmp(bnames[i]->s,"libs")) ps->libs_on=1;
                Expr *target=new_expr(E_NAME,line); target->name=balias[i];
                Stat *as=new_stat(S_ASSIGN,line);
                as->is_import=1;      /* !strict allows import bindings */
                el_add(&as->lhs,target); el_add(&as->rhs,imports[i]);
                blk_add(s->body,as);
            }
            if(nn==1 && !strcmp(bnames[0]->s,"libs")) s->is_libs_import=1;
            return s; }

        case TK_RETURN: {
            Stat *s=new_stat(S_RETURN,line);
            lx_next(&ps->lx);
            if(!BLK_END(ps) && ps->lx.t!=';')
                do{ el_add(&s->rhs,parse_expr(ps)); }while(opt(ps,','));
            opt(ps,';');
            return s; }

        case TK_BREAK: { lx_next(&ps->lx); opt(ps,';'); return new_stat(S_BREAK,line); }

        default: {
            Expr *e=parse_suffixed(ps);
            int cop=0;
            if(ps->lx.t==TK_ADDEQ) cop='+';
            else if(ps->lx.t==TK_SUBEQ) cop='-';
            else if(ps->lx.t==TK_MULEQ) cop='*';
            else if(ps->lx.t==TK_DIVEQ) cop='/';
            if(cop){
                if(e->k!=E_NAME && e->k!=E_INDEX)
                    perr(ps,"cannot assign to this expression");
                lx_next(&ps->lx);
                Stat *s=new_stat(S_ASSIGN,line);
                el_add(&s->lhs,e);
                Expr *bin=new_expr(E_BIN,line); bin->op=cop; bin->a=e; bin->b=parse_expr(ps);
                el_add(&s->rhs,bin);
                return s;
            }
            if(ps->lx.t=='='||ps->lx.t==','){
                Stat *s=new_stat(S_ASSIGN,line);
                el_add(&s->lhs,e);
                while(opt(ps,',')) el_add(&s->lhs,parse_suffixed(ps));
                expect(ps,'=');
                do{ el_add(&s->rhs,parse_expr(ps)); }while(opt(ps,','));
                for(int i=0;i<s->lhs.n;i++)
                    if(s->lhs.e[i]->k!=E_NAME && s->lhs.e[i]->k!=E_INDEX)
                        perr(ps,"cannot assign to this expression");
                return s;
            }
            e=maybe_bare_call(ps,e,line);
            e=maybe_colon_block(ps,e,line);
            if(e->k!=E_CALL&&e->k!=E_METHCALL) perr(ps,"syntax error near unexpected expression");
            e=maybe_trailing_do(ps,e);
            Stat *s=new_stat(S_CALL,line); s->e1=e;
            return s; }
    }
}

static void getlist_add(Parser *ps,Str *n){
    if(ps->nget==ps->getcap){ ps->getcap=ps->getcap?ps->getcap*2:4;
        ps->getlist=(Str**)lrealloc(ps->getlist,sizeof(Str*)*(size_t)ps->getcap); }
    ps->getlist[ps->nget++]=n;
}

static int is_reserved_libname(Str *n){
    const char *s=n?n->s:"";
    return !strcmp(s,"__exports")||!strcmp(s,"__get")||!strcmp(s,"__pack")||!strcmp(s,"__preset")||!strcmp(s,"__presets")||!strcmp(s,"__connect_missing")||
           !strcmp(s,"__import_from")||!strcmp(s,"__import");
}

static Stat *export_assign(Str *exps,Str *name,int line){
    Expr *t=new_expr(E_NAME,line); t->name=exps;
    Expr *k=new_expr(E_STR,line); k->str=name;
    Expr *ix=new_expr(E_INDEX,line); ix->a=t; ix->b=k;
    Expr *v=new_expr(E_NAME,line); v->name=name;
    Stat *s=new_stat(S_ASSIGN,line);
    el_add(&s->lhs,ix); el_add(&s->rhs,v);
    return s;
}

/* `make` export: top-level creates copy into __exports; globals not exported */
static void maybe_export(Parser *ps,Block *b,Stat *s,int line){
    if(!ps->intop || !ps->makename || !s) return;
    Str *exps=str_fromc("__exports");
    if(s->k==S_LOCAL || s->k==S_LOCALFUNC){
        for(int i=0;i<s->nnames;i++){
            if(is_reserved_libname(s->names[i]))
                perr(ps,"'%s' is reserved for the libs system", s->names[i]->s);
            blk_add(b,export_assign(exps,s->names[i],line));
        }
    } else if(s->k==S_ASSIGN && !s->is_import && s->lhs.n==1 && s->rhs.n==1 &&
              s->lhs.e[0]->k==E_NAME && s->rhs.e[0]->k==E_FUNC){
        Str *n=s->lhs.e[0]->name;
        if(is_reserved_libname(n)) perr(ps,"'%s' is reserved for the libs system", n->s);
        blk_add(b,export_assign(exps,n,line));
    }
}

static void connect_wait(Parser *ps,Block *b);
static Block *parse_block(Parser *ps){
    Block *b=(Block*)anew(sizeof(Block));
    int saved_top=ps->intop;
    ps->intop=(ps->fndepth==0 && !ps->topdone);
    if(ps->intop) ps->topdone=1;
    if(ps->bdepth>=200) perr(ps,"blocks nested too deeply");
    int mylevel=ps->bdepth++;
    ps->bst[mylevel].b=b; ps->bst[mylevel].fnd=ps->fndepth;
    while(!BLK_END(ps)){
        int isret = (ps->lx.t==TK_RETURN);
        ps->bst[mylevel].idx=b->n;
        Stat *s=parse_statement(ps);
        if(s){ blk_add(b,s); maybe_export(ps,b,s,s->line);
            if(!(s->k==S_DO && s->is_libs_import)) ps->saw_nonlib=1; }
        ps->nstats++;
        if(isret) break;
    }
    ps->intop=saved_top;
    ps->bdepth=mylevel;
    connect_wait(ps,b);            /* before presets move: it uses statement indexes */
    /* presets are plain data: run them before anything else in the block */
    { int np=0;
      for(int i=0;i<b->n;i++) if(b->s[i]->is_preset) np++;
      if(np>0&&np<b->n){
          Stat **o=(Stat**)anew(sizeof(Stat*)*(size_t)b->n); int k=0;
          for(int i=0;i<b->n;i++) if(b->s[i]->is_preset) o[k++]=b->s[i];
          for(int i=0;i<b->n;i++) if(!b->s[i]->is_preset) o[k++]=b->s[i];
          memcpy(b->s,o,sizeof(Stat*)*(size_t)b->n);
      } }
    return b;
}

/* connect(function.f()): the statement of this block that holds the call waits and runs
   right after `create function f` (when f is created further down in this block).
   Calls inside a function body don't wait: they run when that function runs. */
static void connect_wait(Parser *ps,Block *b){
    if(ps->nsites==0) return;
    int *target=NULL; int any=0;
    for(int j=0;j<b->n;j++){
        Stat *d=b->s[j];
        if(d->k!=S_LOCALFUNC) continue;
        for(int k=0;k<ps->nsites;k++){
            ConnSite *cs=&ps->sites[k];
            Str *nm=d->names[0];
            if(cs->name->len!=nm->len||memcmp(cs->name->s,nm->s,(size_t)nm->len)) continue;
            int L=-1;
            for(int q=0;q<cs->depth;q++) if(cs->blocks[q]==b){ L=q; break; }
            if(L<0) continue;
            int i=cs->idx[L];
            if(cs->fnd!=cs->bfnd[L]){                       /* inside a function body: no wait, */
                if(i<j){                                    /* but that body must see f */
                    int dup=0;
                    for(int z=0;z<j;z++) if(b->s[z]->predeclare&&b->s[z]->names[0]->len==nm->len&&
                                            !memcmp(b->s[z]->names[0]->s,nm->s,(size_t)nm->len)) dup=1;
                    if(!dup) d->predeclare=1;
                }
                continue;
            }
            if(i>=j) continue;                             /* f already exists there */
            if(!target){ target=(int*)anew(sizeof(int)*(size_t)b->n); for(int z=0;z<b->n;z++) target[z]=-1; }
            if(target[i]<j){ target[i]=j; b->s[i]->waitfn=nm; b->s[i]->waitline=d->line; }
            any=1;
        }
    }
    if(!any) return;
    for(int i=0;i<b->n;i++) if(target[i]>=0 && b->s[i]->k==S_RETURN){
        ps->lx.tline=b->s[i]->line;
        perr(ps,"'return' can't wait for function %s - write 'create function %s' above this line",
             b->s[i]->waitfn->s,b->s[i]->waitfn->s);
    }
    Stat **o=(Stat**)anew(sizeof(Stat*)*(size_t)b->n); int n=0;
    for(int j=0;j<b->n;j++){
        if(target[j]>=0) continue;
        o[n++]=b->s[j];
        for(int i=0;i<j;i++) if(target[i]==j) o[n++]=b->s[i];
    }
    memcpy(b->s,o,sizeof(Stat*)*(size_t)b->n);
}

/* 9. BYTECODE (opcodes in luc.h) */

/* 10. COMPILER (AST -> bytecode) */

typedef struct { Str *name; int captured; int dbg; } LocalVar;  /* dbg: index in p->locv */  /* captured: some closure holds it as an upvalue */
typedef struct BlockCnt {
    struct BlockCnt *prev;
    int firstlocal, isloop;
    int breaks[80], nbreaks;
} BlockCnt;

typedef struct FuncState {
    Proto *p;
    struct FuncState *prev;
    LocalVar locals[LUC_MAXREG];
    int nlocals, freereg;
    Str *upnames[LUC_MAXUPVAL];
    BlockCnt *bl;
    Str *source;
    int line;
    int is_command;   /* inside `command` body: direct `return` is forbidden */
} FuncState;

/* Names created by lines that wait for connect(function.f): until such a line has been
   compiled, using the name would silently read a global, so it is an error instead. */
static struct { Str *name; Str *fn; int line, fnline; } g_waitnames[256];
static int g_nwait=0;
static void wait_check(FuncState *fs,Str *n,int line){
    for(int i=0;i<g_nwait;i++){
        Str *w=g_waitnames[i].name;
        if(w->len==n->len&&!memcmp(w->s,n->s,(size_t)n->len)){
            char m[500];
            snprintf(m,sizeof m,"%s:%d: '%s' is created on line %d, and that line waits for "
                     "connect(function.%s) until 'create function %s' (line %d) - use '%s' below that",
                     fs->source->s,line,n->s,g_waitnames[i].line,g_waitnames[i].fn->s,
                     g_waitnames[i].fn->s,g_waitnames[i].fnline,n->s);
            luc_throw(mkobj(LT_STR,str_fromc(m)));
        }
    }
}

static void cerror(FuncState *fs,int line,const char *fmt,...){
    char b[400],m[500]; va_list ap;
    va_start(ap,fmt); vsnprintf(b,sizeof b,fmt,ap); va_end(ap);
    snprintf(m,sizeof m,"%s:%d: %s",fs->source->s,line,b);
    dg_begin(m,"compile");
    dg_split_hint(b);
    dg_set(&g_dg.main,fs->source->s,line,0,0,"");
    luc_throw(mkobj(LT_STR,str_fromc(m)));
}

static int emit(FuncState *fs,uint32_t ins,int line){
    Proto *p=fs->p;
    if(p->ncode==p->ccap){
        p->ccap=p->ccap?p->ccap*2:32;
        p->code =(uint32_t*)lrealloc(p->code ,sizeof(uint32_t)*(size_t)p->ccap);
        p->lines=(int*)lrealloc(p->lines,sizeof(int)*(size_t)p->ccap);
    }
    p->lines[p->ncode]=line;
    p->code[p->ncode]=ins;
    return p->ncode++;
}

/* Patch jump at `pc` to continue at `target` */
static void patch(FuncState *fs,int pc,int target){
    uint32_t ins=fs->p->code[pc];
    int op=GET_OP(ins), a=GET_A(ins);
    fs->p->code[pc]=I_AsBx(op,a,target-(pc+1));
}
static int here(FuncState *fs){ return fs->p->ncode; }

static int addk(FuncState *fs,Value v){
    Proto *p=fs->p;
    for(int i=0;i<p->nk;i++) if(p->k[i].t==v.t && val_rawequal(p->k[i],v)) return i;
    if(p->nk==p->kcap){
        p->kcap=p->kcap?p->kcap*2:8;
        p->k=(Value*)lrealloc(p->k,sizeof(Value)*(size_t)p->kcap);
    }
    p->k[p->nk]=v;
    if(p->nk>=65000) cerror(fs,fs->line,"too many constants");
    return p->nk++;
}
static int addkstr(FuncState *fs,Str *s){ return addk(fs,mkobj(LT_STR,s)); }

static void checkreg(FuncState *fs,int n){
    if(n>=LUC_MAXREG) cerror(fs,fs->line,"function or expression too complex");
    if(n>fs->p->maxstack) fs->p->maxstack=n;
}
static int reserve(FuncState *fs,int n){
    int r=fs->freereg; fs->freereg+=n; checkreg(fs,fs->freereg); return r;
}
static int newlocal(FuncState *fs,Str *name){
    if(fs->nlocals>=LUC_MAXREG-4) cerror(fs,fs->line,"too many local variables");
    fs->locals[fs->nlocals].name=name;
    fs->locals[fs->nlocals].captured=0;
    {   Proto *p=fs->p;                      /* debug name, for "local 'x'" in errors */
        if(p->nlocv==p->locvcap){
            p->locvcap=p->locvcap?p->locvcap*2:8;
            p->locv=(LocVarInfo*)lrealloc(p->locv,sizeof(LocVarInfo)*(size_t)p->locvcap);
        }
        p->locv[p->nlocv].name=name; p->locv[p->nlocv].reg=fs->nlocals;
        p->locv[p->nlocv].startpc=p->ncode; p->locv[p->nlocv].endpc=-1;
        fs->locals[fs->nlocals].dbg=p->nlocv++;
    }
    checkreg(fs,fs->nlocals+1);
    return fs->nlocals++;
}
static int findlocal(FuncState *fs,Str *n){
    for(int i=fs->nlocals-1;i>=0;i--) if(fs->locals[i].name==n) return i;
    return -1;
}
static int findupval(FuncState *fs,Str *n){
    Proto *p=fs->p;
    for(int i=0;i<p->nup;i++) if(fs->upnames[i]==n) return i;
    if(!fs->prev) return -1;
    int r=findlocal(fs->prev,n);
    if(r>=0){
        if(p->nup>=LUC_MAXUPVAL) cerror(fs,fs->line,"too many upvalues");
        fs->prev->locals[r].captured=1;
        p->upvals[p->nup].instack=1; p->upvals[p->nup].idx=(unsigned char)r;
        fs->upnames[p->nup]=n; return p->nup++;
    }
    int u=findupval(fs->prev,n);
    if(u<0) return -1;
    if(p->nup>=LUC_MAXUPVAL) cerror(fs,fs->line,"too many upvalues");
    p->upvals[p->nup].instack=0; p->upvals[p->nup].idx=(unsigned char)u;
    fs->upnames[p->nup]=n; return p->nup++;
}

static void enterblock(FuncState *fs,BlockCnt *bl,int isloop){
    bl->prev=fs->bl; bl->firstlocal=fs->nlocals; bl->isloop=isloop; bl->nbreaks=0;
    fs->bl=bl;
}
static void leaveblock(FuncState *fs,int line){
    BlockCnt *bl=fs->bl;
    /* CLOSE only when a closure captured one of this block's locals (else it is a no-op) */
    int cap=0;
    for(int i=bl->firstlocal;i<fs->nlocals;i++) if(fs->locals[i].captured){ cap=1; break; }
    if(cap) emit(fs,I_ABC(OP_CLOSE,bl->firstlocal,0,0),line);
    for(int i=bl->firstlocal;i<fs->nlocals;i++)
        if(fs->locals[i].dbg>=0&&fs->locals[i].dbg<fs->p->nlocv) fs->p->locv[fs->locals[i].dbg].endpc=fs->p->ncode;
    fs->nlocals=bl->firstlocal; fs->freereg=fs->nlocals; fs->bl=bl->prev;
}
static void patch_breaks(FuncState *fs,BlockCnt *bl,int target){
    for(int i=0;i<bl->nbreaks;i++) patch(fs,bl->breaks[i],target);
}

/* forward decls */
static void exprd(FuncState *fs,Expr *e,int reg);
static int  comp_call(FuncState *fs,Expr *e,int nres);
static void comp_block(FuncState *fs,Block *b);
static Proto *compile_proto(FuncState *parent,FuncBody *fb,Str *source,int karatsuba,int strict,int mkmod);

static int multiret(Expr *e){ return e->k==E_CALL||e->k==E_METHCALL||e->k==E_VARARG; }

/* Compile e to `nres` results (nres<0 = all) */
static int comp_multi(FuncState *fs,Expr *e,int nres){
    if(e->k==E_CALL||e->k==E_METHCALL) return comp_call(fs,e,nres);
/* vararg */
    int r=reserve(fs,1);
    emit(fs,I_ABC(OP_VARARG,r,nres<0?0:nres+1,0),e->line);
    if(nres>1) reserve(fs,nres-1);
    return r;
}

/* Compile expr to temp reg */
static int exprtmp(FuncState *fs,Expr *e){
    if(e->k==E_NAME){
        int r=findlocal(fs,e->name);
        if(r>=0) return r;
    }
    int r=reserve(fs,1);
    exprd(fs,e,r);
    return r;
}

/* Fused x.append: dot-form only; colon-form keeps explicit self */
static int is_append_call(Expr *e,Expr **pself){
    if(e->k==E_CALL && e->a && e->a->k==E_INDEX && e->a->b && e->a->b->k==E_STR &&
       e->a->b->str && e->a->b->str->len==6 &&
       memcmp(e->a->b->str->s,"append",6)==0){ *pself=e->a->a; return 1; }
    return 0;
}

static int comp_call(FuncState *fs,Expr *e,int nres){
    Expr *aself=NULL;
    if(is_append_call(e,&aself)){
        /* APPEND layout: self at func, args after; B=count, C=nres as CALL */
        int func=fs->freereg;
        reserve(fs,1);
        exprd(fs,aself,func);
        int nargs=0, multi=0;
        for(int i=0;i<e->args.n;i++){
            Expr *a=e->args.e[i];
            if(i==e->args.n-1 && multiret(a)){ comp_multi(fs,a,-1); multi=1; }
            else { int r=reserve(fs,1); exprd(fs,a,r); nargs++; }
        }
        emit(fs,I_ABC(OP_APPEND,func,multi?0:nargs,nres<0?0:nres+1),e->line);
        fs->freereg = func + (nres<0?1:(nres>0?nres:0));
        checkreg(fs,fs->freereg+1);
        return func;
    }
    int func=fs->freereg;
    int nargs=0;
    if(e->k==E_METHCALL){
        reserve(fs,2);
        exprd(fs,e->a,func+1);                       /* self object */
        int t=reserve(fs,1);
        emit(fs,I_ABx(OP_LOADK,t,addkstr(fs,e->name)),e->line);
        /* SELF, not GETTABLE: self is passed explicitly, so built-in methods are fetched raw
           instead of allocating a bound-method object on every obj:m() call */
        emit(fs,I_ABC(OP_SELF,func,func+1,t),e->line);
        fs->freereg=func+2;
        nargs=1;
    } else {
        reserve(fs,1);
        exprd(fs,e->a,func);
    }
    int multi=0;
    for(int i=0;i<e->args.n;i++){
        Expr *a=e->args.e[i];
        if(i==e->args.n-1 && multiret(a)){ comp_multi(fs,a,-1); multi=1; }
        else { int r=reserve(fs,1); exprd(fs,a,r); nargs++; }
    }
    emit(fs,I_ABC(OP_CALL,func,multi?0:nargs+1,nres<0?0:nres+1),e->line);
    fs->freereg = func + (nres<0?1:(nres>0?nres:0));
    checkreg(fs,fs->freereg+1);
    return func;
}

/* table / list constructor */
static void comp_ctor(FuncState *fs,Expr *e,int reg){
    int islist=(e->k==E_LIST);
    int save=fs->freereg;
    int tmp=reserve(fs,1);
    emit(fs,I_ABC(OP_NEWTABLE,tmp,islist,0),e->line);
    int pending=0, startidx=1;
    for(int i=0;i<e->fields.n;i++){
        Expr *k=e->fields.k[i], *v=e->fields.v[i];
        if(k){
            if(pending){ emit(fs,I_ABC(OP_SETLIST,tmp,pending,startidx),e->line);
                         startidx+=pending; pending=0; fs->freereg=tmp+1; }
            int rb=reserve(fs,1); exprd(fs,k,rb);
            int rc=reserve(fs,1); exprd(fs,v,rc);
            emit(fs,I_ABC(OP_SETTABLE,tmp,rb,rc),e->line);
            fs->freereg=tmp+1;
        } else if(i==e->fields.n-1 && multiret(v)){
            if(pending){ emit(fs,I_ABC(OP_SETLIST,tmp,pending,startidx),e->line);
                         startidx+=pending; pending=0; fs->freereg=tmp+1; }
            comp_multi(fs,v,-1);
            emit(fs,I_ABC(OP_SETLIST,tmp,0,startidx),e->line);
            fs->freereg=tmp+1;
        } else if(startidx+pending>240){
/* Long literal: use explicit index stores */
            if(pending){ emit(fs,I_ABC(OP_SETLIST,tmp,pending,startidx),e->line);
                         startidx+=pending; pending=0; fs->freereg=tmp+1; }
            int rb=reserve(fs,1);
            emit(fs,I_ABx(OP_LOADK,rb,addk(fs,mknum((double)startidx))),e->line);
            int rc=reserve(fs,1); exprd(fs,v,rc);
            emit(fs,I_ABC(OP_SETTABLE,tmp,rb,rc),e->line);
            fs->freereg=tmp+1; startidx++;
        } else {
            int r=reserve(fs,1); exprd(fs,v,r); pending++;
            if(pending>=40){ emit(fs,I_ABC(OP_SETLIST,tmp,pending,startidx),e->line);
                             startidx+=pending; pending=0; fs->freereg=tmp+1; }
        }
    }
    if(pending) emit(fs,I_ABC(OP_SETLIST,tmp,pending,startidx),e->line);
    if(tmp!=reg) emit(fs,I_ABC(OP_MOVE,reg,tmp,0),e->line);
    fs->freereg=save;
}

static int binop2op(int op){
    switch(op){
        case '+':return OP_ADD; case '-':return OP_SUB; case '*':return OP_MUL;
        case '/':return OP_DIV; case '%':return OP_MOD; case '^':return OP_POW;
        case TK_CONCAT:return OP_CONCAT;
        case TK_EQ:return OP_EQ;  case TK_NE:return OP_NE;
        case '<':return OP_LT;    case TK_LE:return OP_LE;
        case '>':return OP_GT;    case TK_GE:return OP_GE;
        case TK_IN:return OP_IN;
        default: return OP_ADD;
    }
}

static void exprd(FuncState *fs,Expr *e,int reg){
    fs->line=e->line;
    switch(e->k){
        case E_NIL:   emit(fs,I_ABC(OP_LOADNIL,reg,0,0),e->line); break;
        case E_TRUE:  emit(fs,I_ABC(OP_LOADBOOL,reg,1,0),e->line); break;
        case E_FALSE: emit(fs,I_ABC(OP_LOADBOOL,reg,0,0),e->line); break;
        case E_NUM:   emit(fs,I_ABx(OP_LOADK,reg,addk(fs,mknum(e->num))),e->line); break;
        case E_STR:   emit(fs,I_ABx(OP_LOADK,reg,addkstr(fs,e->str)),e->line); break;
        case E_VARARG:emit(fs,I_ABC(OP_VARARG,reg,2,0),e->line); break;
        case E_NAME: {
            int r=findlocal(fs,e->name);
            if(r>=0){ if(r!=reg) emit(fs,I_ABC(OP_MOVE,reg,r,0),e->line); break; }
            int u=findupval(fs,e->name);
            if(u>=0){ emit(fs,I_ABC(OP_GETUPVAL,reg,u,0),e->line); break; }
            if(g_nwait) wait_check(fs,e->name,e->line);
            emit(fs,I_ABx(OP_GETGLOBAL,reg,addkstr(fs,e->name)),e->line);
            break; }
        case E_INDEX: {
            int save=fs->freereg;
            int rb=exprtmp(fs,e->a), rc=exprtmp(fs,e->b);
            emit(fs,I_ABC(OP_GETTABLE,reg,rb,rc),e->line);
            fs->freereg=save; break; }
        case E_CALL: case E_METHCALL: {
            int save=fs->freereg;
            int f=comp_call(fs,e,1);
            if(f!=reg) emit(fs,I_ABC(OP_MOVE,reg,f,0),e->line);
            fs->freereg=save; break; }
        case E_TABLE: case E_LIST: comp_ctor(fs,e,reg); break;
        case E_SLICE: {
            int save=fs->freereg;
            int rt=exprtmp(fs,e->a);
            int rs=reserve(fs,2);
            if(e->b) exprd(fs,e->b,rs); else emit(fs,I_ABC(OP_LOADNIL,rs,0,0),e->line);
            if(e->c) exprd(fs,e->c,rs+1); else emit(fs,I_ABC(OP_LOADNIL,rs+1,0,0),e->line);
            emit(fs,I_ABC(OP_SLICE,reg,rt,rs),e->line);
            fs->freereg=save; break; }
        case E_FUNC: {
            Proto *np=compile_proto(fs,e->fb,fs->source,0,0,0);
            Proto *p=fs->p;
            if(p->np==p->pcap){ p->pcap=p->pcap?p->pcap*2:4;
                p->p=(Proto**)lrealloc(p->p,sizeof(Proto*)*(size_t)p->pcap); }
            p->p[p->np]=np;
            emit(fs,I_ABx(OP_CLOSURE,reg,p->np),e->line);
            p->np++;
            break; }
        case E_AND: {
            exprd(fs,e->a,reg);
            int j=emit(fs,I_AsBx(OP_JMPIFNOT,reg,0),e->line);
            exprd(fs,e->b,reg);
            patch(fs,j,here(fs));
            break; }
        case E_OR: {
            exprd(fs,e->a,reg);
            int j=emit(fs,I_AsBx(OP_JMPIF,reg,0),e->line);
            exprd(fs,e->b,reg);
            patch(fs,j,here(fs));
            break; }
        case E_UN: {
            if(e->op=='('){ exprd(fs,e->a,reg); break; }
            int save=fs->freereg;
            int rb=exprtmp(fs,e->a);
            int op = e->op=='-'?OP_UNM : (e->op=='#'?OP_LEN:OP_NOT);
            emit(fs,I_ABC(op,reg,rb,0),e->line);
            fs->freereg=save; break; }
        case E_BIN: {
            int save=fs->freereg;
            int rb=exprtmp(fs,e->a), rc=exprtmp(fs,e->b);
            emit(fs,I_ABC(binop2op(e->op),reg,rb,rc),e->line);
            fs->freereg=save; break; }
    }
}

/* Compile expr list into nvars regs at `base` */
static void adjust_assign(FuncState *fs,int nvars,EList *rhs,int base){
    int n=rhs->n;
    for(int i=0;i<n;i++){
        Expr *e=rhs->e[i];
        if(i==n-1 && i<nvars && multiret(e)){
            int want=nvars-i;
            fs->freereg=base+i;
            comp_multi(fs,e,want);
            fs->freereg=base+nvars;
            return;
        }
        if(i<nvars){ fs->freereg=base+i; reserve(fs,1); exprd(fs,e,base+i); }
        else { int t=reserve(fs,1); exprd(fs,e,t); fs->freereg=base+nvars>t?base+nvars:t; }
    }
    for(int i=n;i<nvars;i++){ fs->freereg=base+i; reserve(fs,1);
        emit(fs,I_ABC(OP_LOADNIL,base+i,0,0),fs->line); }
    fs->freereg=base+nvars;
    checkreg(fs,fs->freereg);
}

/* Pure index exprs: safe to eval once when fusing X[k] <op>= e */
static int pure_index_expr(Expr *e){
    switch(e->k){
        case E_NAME: case E_NUM: case E_STR:
        case E_NIL: case E_TRUE: case E_FALSE: return 1;
        case E_INDEX: return pure_index_expr(e->a)&&pure_index_expr(e->b);
        default: return 0;
    }
}
static int same_index_expr(Expr *a,Expr *b){
    if(!a||!b||a->k!=b->k) return 0;
    switch(a->k){
        case E_NAME: return a->name==b->name;      /* interned */
        case E_NUM: return a->num==b->num;
        case E_STR: return a->str==b->str;
        case E_NIL: case E_TRUE: case E_FALSE: return 1;
        case E_INDEX: return same_index_expr(a->a,b->a)&&same_index_expr(a->b,b->b);
        default: return 0;
    }
}
/* Fuse X[k] <op>= e with pure identical X,k; 1=fused, 0=generic */
static int try_compound(FuncState *fs,Stat *s){
    if(s->lhs.n!=1||s->rhs.n!=1) return 0;
    Expr *lhs=s->lhs.e[0], *rhs=s->rhs.e[0];
    if(!lhs||lhs->k!=E_INDEX||!rhs||rhs->k!=E_BIN) return 0;
    int op=0;
    if(rhs->op=='+') op=OP_ADDEQ; else if(rhs->op=='-') op=OP_SUBEQ;
    else if(rhs->op=='*') op=OP_MULEQ; else if(rhs->op=='/') op=OP_DIVEQ;
    else return 0;
    if(!rhs->a||rhs->a->k!=E_INDEX||!rhs->b) return 0;
    if(!same_index_expr(lhs,rhs->a)) return 0;
    if(!pure_index_expr(lhs->a)||!pure_index_expr(lhs->b)) return 0;
    int save=fs->freereg;
    int rt=exprtmp(fs,lhs->a), rk=exprtmp(fs,lhs->b);
    int rv=reserve(fs,1); exprd(fs,rhs->b,rv);
    emit(fs,I_ABC(op,rt,rk,rv),s->line);
    fs->freereg=save;
    return 1;
}

/* Expression kinds whose code writes the destination register only as its last step. */
static int direct_safe(Expr *e){
    switch(e->k){
        case E_BIN: case E_INDEX: case E_NUM: case E_STR: case E_NIL: case E_TRUE: case E_FALSE:
        case E_TABLE: case E_LIST: case E_SLICE: case E_FUNC: case E_NAME:
            return 1;
        case E_UN: return e->op=='('? direct_safe(e->a) : 1;
        default: return 0;   /* and/or write the target early; calls use their own slot */
    }
}
static void store_to(FuncState *fs,Expr *lhs,int valreg,int line){
    if(lhs->k==E_NAME){
        int r=findlocal(fs,lhs->name);
        if(r>=0){ if(r!=valreg) emit(fs,I_ABC(OP_MOVE,r,valreg,0),line); return; }
        int u=findupval(fs,lhs->name);
        if(u>=0){ emit(fs,I_ABC(OP_SETUPVAL,valreg,u,0),line); return; }
        if(g_nwait) wait_check(fs,lhs->name,line);
        emit(fs,I_ABx(OP_SETGLOBAL,valreg,addkstr(fs,lhs->name)),line);
        return;
    }
    int save=fs->freereg;
    int rt=exprtmp(fs,lhs->a), rk=exprtmp(fs,lhs->b);
    emit(fs,I_ABC(OP_SETTABLE,rt,rk,valreg),line);
    fs->freereg=save;
}

/* !strict decl check: true for locals or captured upvals; globals not declared */
static int strict_declared(FuncState *fs,Str *n){
    for(FuncState *f=fs; f; f=f->prev){
        for(int i=f->nlocals-1;i>=0;i--) if(f->locals[i].name==n) return 1;
        for(int i=0;i<f->p->nup;i++) if(f->upnames[i]==n) return 1;
    }
    return 0;
}

static void comp_stat(FuncState *fs,Stat *s){
    fs->line=s->line;
    switch(s->k){
        case S_LOCAL: {
            int base=fs->nlocals;
            fs->freereg=base;
            adjust_assign(fs,s->nnames,&s->rhs,base);
            for(int i=0;i<s->nnames;i++) newlocal(fs,s->names[i]);
            fs->freereg=fs->nlocals;
            break; }
        case S_LOCALFUNC: {
            int r=s->predeclare ? s->preslot : newlocal(fs,s->names[0]);
            fs->freereg=fs->nlocals;
            Expr fe; memset(&fe,0,sizeof fe);
            fe.k=E_FUNC; fe.line=s->line; fe.fb=s->fb;
            exprd(fs,&fe,r);
            fs->freereg=fs->nlocals;
            break; }
        case S_ASSIGN: {
            if(fs->p->uses_strict && !s->is_import){
                /* !strict: `name=` needs `create` local; t.k=v stays allowed */
                for(int i=0;i<s->lhs.n;i++){
                    Expr *lhs=s->lhs.e[i];
                    if(lhs->k==E_NAME && !strict_declared(fs,lhs->name))
                        cerror(fs,s->line,"strict: assignment to undeclared variable '%s' - declare with 'create %s = ...'",
                               lhs->name?lhs->name->s:"?", lhs->name?lhs->name->s:"?");
                }
            }
            if(try_compound(fs,s)){ fs->freereg=fs->nlocals; break; }
            if(s->lhs.n==1 && s->rhs.n==1 && s->lhs.e[0]->k==E_NAME && direct_safe(s->rhs.e[0])){
                /* x = expr for a local x: compute straight into x's register (no temp + MOVE).
                   Only for expression kinds that read every operand before writing the target. */
                int r=findlocal(fs,s->lhs.e[0]->name);
                if(r>=0){ exprd(fs,s->rhs.e[0],r); fs->freereg=fs->nlocals; break; }
            }
            int base=fs->freereg;
            adjust_assign(fs,s->lhs.n,&s->rhs,base);
            for(int i=s->lhs.n-1;i>=0;i--) store_to(fs,s->lhs.e[i],base+i,s->line);
            fs->freereg=fs->nlocals;
            break; }
        case S_CALL: {
            int save=fs->freereg;
            comp_call(fs,s->e1,0);
            fs->freereg=save;
            break; }
        case S_DO: {
            BlockCnt bl; enterblock(fs,&bl,0);
            comp_block(fs,s->body);
            leaveblock(fs,s->line);
            break; }
        case S_IF: {
            int endjmps[64],ne=0;
            for(int i=0;i<s->clauses.n;i++){
                int save=fs->freereg;
                int r=reserve(fs,1);
                exprd(fs,s->clauses.cond[i],r);
                fs->freereg=save;
                int jf=emit(fs,I_AsBx(OP_JMPIFNOT,r,0),s->line);
                BlockCnt bl; enterblock(fs,&bl,0);
                comp_block(fs,s->clauses.blk[i]);
                leaveblock(fs,s->line);
                if(i<s->clauses.n-1 || s->elseblk){
                    if(ne<64) endjmps[ne++]=emit(fs,I_AsBx(OP_JMP,0,0),s->line);
                }
                patch(fs,jf,here(fs));
            }
            if(s->elseblk){
                BlockCnt bl; enterblock(fs,&bl,0);
                comp_block(fs,s->elseblk);
                leaveblock(fs,s->line);
            }
            for(int i=0;i<ne;i++) patch(fs,endjmps[i],here(fs));
            break; }
        case S_WHILE: {
            int start=here(fs);
            int save=fs->freereg;
            int r=reserve(fs,1);
            exprd(fs,s->e1,r);
            fs->freereg=save;
            int jf=emit(fs,I_AsBx(OP_JMPIFNOT,r,0),s->line);
            BlockCnt bl; enterblock(fs,&bl,1);
            comp_block(fs,s->body);
            leaveblock(fs,s->line);
            patch(fs,emit(fs,I_AsBx(OP_JMP,0,0),s->line),start);
            patch(fs,jf,here(fs));
            patch_breaks(fs,&bl,here(fs));
            break; }
        case S_REPEAT: {
            int start=here(fs);
            BlockCnt bl; enterblock(fs,&bl,1);
/* Cond sees body locals, eval before leaveblock */
            comp_block(fs,s->body);
            int save=fs->freereg;
            int r=reserve(fs,1);
            exprd(fs,s->e1,r);
            fs->freereg=save;
            int jf=emit(fs,I_AsBx(OP_JMPIFNOT,r,0),s->line);
            leaveblock(fs,s->line);
            patch(fs,jf,start);
/* Fallthrough when true */
            patch_breaks(fs,&bl,here(fs));
            break; }
        case S_NUMFOR: {
            int base=fs->nlocals;
            fs->freereg=base;
            int r0=reserve(fs,1); exprd(fs,s->e1,r0);
            int r1=reserve(fs,1); exprd(fs,s->e2,r1);
            int r2=reserve(fs,1);
            if(s->e3) exprd(fs,s->e3,r2);
            else emit(fs,I_ABx(OP_LOADK,r2,addk(fs,mknum(1))),s->line);
            BlockCnt bl; enterblock(fs,&bl,1);
            newlocal(fs,str_fromc("(for state)"));
            newlocal(fs,str_fromc("(for limit)"));
            newlocal(fs,str_fromc("(for step)"));
            newlocal(fs,s->names[0]);
            fs->freereg=fs->nlocals;
            int prep=emit(fs,I_AsBx(OP_FORPREP,base,0),s->line);
            int body=here(fs);
            comp_block(fs,s->body);
            leaveblock(fs,s->line);
            int loop=emit(fs,I_AsBx(OP_FORLOOP,base,0),s->line);
            patch(fs,loop,body);
            patch(fs,prep,loop);
            patch_breaks(fs,&bl,here(fs));
            break; }
        case S_GENFOR: {
            int base=fs->nlocals;
            fs->freereg=base;
            adjust_assign(fs,3,&s->rhs,base);
            BlockCnt bl; enterblock(fs,&bl,1);
            newlocal(fs,str_fromc("(for gen)"));
            newlocal(fs,str_fromc("(for state)"));
            newlocal(fs,str_fromc("(for ctrl)"));
            for(int i=0;i<s->nnames;i++) newlocal(fs,s->names[i]);
            fs->freereg=fs->nlocals;
            checkreg(fs,fs->nlocals+3);
            int prep=emit(fs,I_AsBx(OP_JMP,0,0),s->line);
            int body=here(fs);
            comp_block(fs,s->body);
            leaveblock(fs,s->line);
            int tfor=emit(fs,I_ABC(OP_TFORLOOP,base,0,s->nnames),s->line);
            patch(fs,emit(fs,I_AsBx(OP_JMP,0,0),s->line),body);
            patch(fs,prep,tfor);
            patch_breaks(fs,&bl,here(fs));
            break; }
        case S_RANGE: {
/* FORPREP receives step, exclusive limit, and initial index. */
            int base=fs->nlocals;
            fs->freereg=base;
            int r0=reserve(fs,1); exprd(fs,s->e1,r0);
            int r1=reserve(fs,1); exprd(fs,s->e2,r1);
            int r2=reserve(fs,1); exprd(fs,s->e3,r2);
            BlockCnt bl; enterblock(fs,&bl,1);
            newlocal(fs,str_fromc("(for state)"));
            newlocal(fs,str_fromc("(for limit)"));
            newlocal(fs,str_fromc("(for step)"));
            newlocal(fs,s->nnames?s->names[0]:str_fromc("(i)"));
            fs->freereg=fs->nlocals;
            int prep=emit(fs,I_AsBx(OP_FORPREP,base,0),s->line);
            int body=here(fs);
            comp_block(fs,s->body);
            leaveblock(fs,s->line);
            int loop=emit(fs,I_AsBx(OP_FORLOOP,base,0),s->line);
            patch(fs,loop,body);
            patch(fs,prep,loop);
            patch_breaks(fs,&bl,here(fs));
            break; }
        case S_ITER: {
/* repeat a[,b] in expr: value/index or key/value */
            int base=fs->nlocals;
            fs->freereg=base;
            int r0=reserve(fs,1); exprd(fs,s->e1,r0);
            int r1=reserve(fs,1); emit(fs,I_ABC(OP_LOADNIL,r1,0,0),s->line);
            reserve(fs,2);                      /* out1/out2 slots */
            BlockCnt bl; enterblock(fs,&bl,1);
            newlocal(fs,str_fromc("(iter target)"));
            newlocal(fs,str_fromc("(iter state)"));
            newlocal(fs,s->names[0]);
            if(s->nnames>1) newlocal(fs,s->names[1]);
            fs->freereg=fs->nlocals;
            int prep=emit(fs,I_AsBx(OP_JMP,0,0),s->line);
            int body=here(fs);
            comp_block(fs,s->body);
            leaveblock(fs,s->line);
            int nxt=emit(fs,I_ABC(OP_NEXT,base,0,0),s->line);
            patch(fs,emit(fs,I_AsBx(OP_JMP,0,0),s->line),body);
            patch(fs,prep,nxt);
            patch_breaks(fs,&bl,here(fs));
            break; }
        case S_RETURN: {
            if(fs->is_command)
                cerror(fs,s->line,"'return' is not allowed inside 'command' (commands run, they don't return values - use 'function' for values)");
            int base=fs->freereg;
            int n=s->rhs.n, multi=0;
            for(int i=0;i<n;i++){
                Expr *e=s->rhs.e[i];
                if(i==n-1 && multiret(e)){ fs->freereg=base+i; comp_multi(fs,e,-1); multi=1; }
                else { fs->freereg=base+i; reserve(fs,1); exprd(fs,e,base+i); }
            }
            emit(fs,I_ABC(OP_RETURN,base,multi?0:n+1,0),s->line);
            fs->freereg=fs->nlocals;
            break; }
        case S_BREAK: {
            BlockCnt *b=fs->bl;
            while(b && !b->isloop) b=b->prev;
            if(!b) cerror(fs,s->line,"'break' outside a loop");
            emit(fs,I_ABC(OP_CLOSE,b->firstlocal,0,0),s->line);
            if(b->nbreaks<80) b->breaks[b->nbreaks++]=emit(fs,I_AsBx(OP_JMP,0,0),s->line);
            break; }
    }
}

static void comp_block(FuncState *fs,Block *b){
    int base=g_nwait;
    for(int i=0;i<b->n;i++){                   /* connect(function.f) inside earlier bodies */
        Stat *s=b->s[i];
        if(s->predeclare && s->k==S_LOCALFUNC){
            s->preslot=newlocal(fs,s->names[0]);
            emit(fs,I_ABC(OP_LOADNIL,s->preslot,0,0),s->line);
            fs->freereg=fs->nlocals;
        }
    }
    for(int i=0;i<b->n;i++){
        Stat *s=b->s[i];
        if(s->waitfn && s->k==S_LOCAL)
            for(int j=0;j<s->nnames&&g_nwait<256;j++){
                g_waitnames[g_nwait].name=s->names[j]; g_waitnames[g_nwait].fn=s->waitfn;
                g_waitnames[g_nwait].line=s->line; g_waitnames[g_nwait].fnline=s->waitline; g_nwait++;
            }
    }
    for(int i=0;i<b->n;i++){
        Stat *s=b->s[i];
        if(s->waitfn && s->k==S_LOCAL){          /* its turn: the names become real */
            for(int j=0;j<s->nnames;j++)
                for(int q=base;q<g_nwait;q++)
                    if(g_waitnames[q].name==s->names[j]){ g_waitnames[q]=g_waitnames[--g_nwait]; break; }
        }
        comp_stat(fs,s);
    }
    g_nwait=base;
}

static Proto *compile_proto(FuncState *parent,FuncBody *fb,Str *source,int karatsuba,int strict,int mkmod){
    FuncState fs; memset(&fs,0,sizeof fs);
    fs.prev=parent;
    fs.p=proto_new();
    /* !karatsuba/!strict per chunk: children inherit, imports don't */
    fs.p->uses_karatsuba = karatsuba || (parent && parent->p->uses_karatsuba);
    fs.p->uses_strict = strict || (parent && parent->p->uses_strict);
    fs.is_command = fb->is_command ? 1 : 0;
    fs.p->source=source;
    fs.p->name=fb->name?fb->name:str_fromc("?");
    fs.p->nparams=fb->nparams;
    fs.p->isvararg=fb->isvararg;
    fs.source=source;
    fs.line=fb->line;
    for(int i=0;i<fb->nparams;i++) newlocal(&fs,fb->params[i]);
    fs.freereg=fs.nlocals;
    fs.p->maxstack = fs.nlocals+2;
    /* `make` parts return export table (run discards it) */
    int exreg=-1;
    if(mkmod && !parent){
        exreg=newlocal(&fs,str_fromc("__exports"));
        fs.freereg=fs.nlocals;
        int tmp=reserve(&fs,1);
        emit(&fs,I_ABC(OP_NEWTABLE,tmp,0,0),fb->line);
        emit(&fs,I_ABC(OP_MOVE,exreg,tmp,0),fb->line);
        fs.freereg=fs.nlocals;
    }
    BlockCnt bl; enterblock(&fs,&bl,0);
    comp_block(&fs,fb->body);
    leaveblock(&fs,fb->line);
    if(exreg>=0){
        int base=reserve(&fs,1);
        emit(&fs,I_ABC(OP_MOVE,base,exreg,0),fb->line);
        emit(&fs,I_ABC(OP_RETURN,base,2,0),fb->line);
    } else emit(&fs,I_ABC(OP_RETURN,0,1,0),fb->line);
    if(fs.p->maxstack<2) fs.p->maxstack=2;
    fs.p->linedef=fb->line;
    for(int i=0;i<fs.p->nlocv;i++) if(fs.p->locv[i].endpc<0) fs.p->locv[i].endpc=fs.p->ncode;
    if(fs.p->nup>0){
        fs.p->upnm=(Str**)lcalloc(sizeof(Str*)*(size_t)fs.p->nup);
        for(int i=0;i<fs.p->nup;i++) fs.p->upnm[i]=fs.upnames[i];
    }
#ifdef LUC_DISASM
    if(getenv("LUC_DIS")){
        static const char *nm[]={"MOVE","LOADK","LOADNIL","LOADBOOL","GETGLOBAL","SETGLOBAL","GETUPVAL","SETUPVAL","GETTABLE","SETTABLE","NEWTABLE","SETLIST","SELF","ADD","SUB","MUL","DIV","MOD","POW","UNM","NOT","LEN","CONCAT","EQ","NE","LT","LE","GT","GE","IN","JMP","JMPIF","JMPIFNOT","CALL","RETURN","CLOSURE","VARARG","CLOSE","FORPREP","FORLOOP","TFORLOOP","SLICE","NEXT","APPEND","ADDEQ","SUBEQ","MULEQ","DIVEQ","LOADKA","LOADKC","EQJ","NEJ","LTJ","LEJ","GTJ","GEJ","LOADKG","LOADKS","?","?","?","?","?","?","?","?","?","?","?","?","?","?","?","?","?","?"};
        fprintf(stderr,"-- proto %s line %d (%d ins)\n",fb->name?fb->name->s:"?",fb->line,fs.p->ncode);
        for(int i=0;i<fs.p->ncode;i++){ uint32_t c=fs.p->code[i];
            fprintf(stderr,"%4d [%3d] %-9s A=%d B=%d C=%d Bx=%d sBx=%d\n",i,fs.p->lines[i],nm[GET_OP(c)],GET_A(c),GET_B(c),GET_C(c),GET_Bx(c),GET_sBx(c)); }
    }
#endif
    return fs.p;
}

/* Compile chunk to main closure */
Closure *luc_compile(const char *src,int len,const char *chunkname){
    Parser ps; memset(&ps,0,sizeof ps);
    luc_dg_add_source(chunkname,src,len);           /* for the code shown in error reports */
    int karatsuba=0, strict=0, ndir=0;
    /* !karatsuba/!strict: leading lines only, one per line */
    for(;;){
        int consumed=0;
        if(len>10 && !strncmp(src,"!karatsuba",10) &&
           (len==10||src[10]=='\n'||src[10]=='\r'||src[10]==' '||src[10]=='\t')){
            karatsuba=1;
            consumed=10;
        } else if(len>7 && !strncmp(src,"!strict",7) &&
           (len==7||src[7]=='\n'||src[7]=='\r'||src[7]==' '||src[7]=='\t')){
            strict=1;
            consumed=7;
        } else if(len>0 && src[0]=='!' &&
           (len==1||src[1]=='\n'||src[1]=='\r'||src[1]==' '||src[1]=='\t'||(src[1]>='a'&&src[1]<='z'))){
            /* Unknown !directive: fail loudly, avoid silent typo like !strcit */
            int e=1;
            while(e<len && src[e]!='\n' && src[e]!='\r' && e<32) e++;
            char b[32]; int n=e<31?e:31;
            memcpy(b,src,(size_t)n); b[n]=0;
            Str *s=str_fromc(chunkname);
            char m[96]; snprintf(m,sizeof m,"%s:1: unknown directive '%s' (expected '!strict' or '!karatsuba')",s->s,b);
            luc_throw(mkobj(LT_STR,str_fromc(m)));
        }
        if(!consumed) break;
        while(consumed<len && src[consumed]!='\n') consumed++;
        if(consumed<len) consumed++;
        src+=consumed; len-=consumed;
        ndir++;   /* each directive eats exactly one source line */
    }
    ps.strict=strict; ps.lx.strict=strict;
    ps.lx.p=src; ps.lx.end=src+len; ps.lx.line=1+ndir; ps.lx.buf=src;
    ps.lx.source=str_fromc(chunkname);
    lx_next(&ps.lx);
    Block *b=parse_block(&ps);
    if(ps.lx.t!=TK_EOF) perr(&ps,"'<eof>' expected");
    for(int i=0;i<ps.nconnpre;i++) if(!namelist_has(ps.decpre,ps.ndecpre,ps.connpre[i])){
        ps.lx.tline=ps.connpreline[i];
        perr(&ps,"connect(preset.%s()): there is no 'create preset %s()' in this file",ps.connpre[i]->s,ps.connpre[i]->s);
    }
    for(int i=0;i<ps.nconnfn;i++) if(!namelist_has(ps.decfn,ps.ndecfn,ps.connfn[i])){
        ps.lx.tline=ps.connfnline[i];
        perr(&ps,"connect(function.%s()): there is no 'create function %s' in this file",ps.connfn[i]->s,ps.connfn[i]->s);
    }
    FuncBody fb; memset(&fb,0,sizeof fb);
    fb.body=b; fb.isvararg=1; fb.line=0; fb.name=str_fromc("main chunk");
    fb.params=(Str**)anew(sizeof(Str*)*2);
    Proto *p=compile_proto(NULL,&fb,ps.lx.source,karatsuba,strict,ps.makename!=NULL);
    return closure_new(p);
}

/* 11. VM */

YieldPt *g_yp=NULL;
static int g_cdepth=0;

static void vm_execute(LucState *L,int baselevel);int  vm_call(LucState *L,int func,int nargs,int nres);

static Upval *find_upval(LucState *L,int idx){
    Upval **pp=&L->openupv;
    while(*pp && (*pp)->idx > idx) pp=&(*pp)->next;
    if(*pp && (*pp)->idx==idx) return *pp;
    Upval *u=(Upval*)newobj(sizeof(Upval),LT_UPVAL);
    u->L=L; u->idx=idx; u->isclosed=0; u->closed=NIL;
    u->next=*pp; *pp=u;
    return u;
}
void close_upvals(LucState *L,int level){
    while(L->openupv && L->openupv->idx>=level){
        Upval *u=L->openupv;
        L->openupv=u->next;
        u->closed=L->stack[u->idx];
        u->isclosed=1; u->next=NULL;
    }
}

static double arith_num(Value v){
    if(v.t==LT_NUM) return v.u.n;
    if(v.t==LT_STR){ double d; if(str2num(AS_STR(v)->s,AS_STR(v)->len,&d)) return d; }
    luc_error("attempt to perform arithmetic on a %s value",type_name(v));
    return 0;
}
static Value vm_concat(Value a,Value b){
    if(((a.t==LT_STR||a.t==LT_NUM)&&(b.t==LT_STR||b.t==LT_NUM))
       || a.t==LT_LIST||b.t==LT_LIST||a.t==LT_TABLE||b.t==LT_TABLE){
        Str *x=tostr(a), *y;
        if(b.t==LT_TABLE && V.cur){
            /* __tostring may run code (and the GC): keep x on the stack meanwhile */
            LucState *L=V.cur;
            ensure_stack(L,L->top+4);
            L->stack[L->top++]=mkobj(LT_STR,x);
            y=tostr(b);
            L->top--;
        } else y=tostr(b);
        return mkobj(LT_STR,str_concat(x,y));
    }
    luc_error("attempt to concatenate a %s value",
              (a.t==LT_STR||a.t==LT_NUM)?type_name(b):type_name(a));
    return NIL;
}
int vm_lessthan(Value a,Value b,int orequal){
    if(a.t==LT_NUM&&b.t==LT_NUM) return orequal? a.u.n<=b.u.n : a.u.n<b.u.n;
    if(a.t==LT_STR&&b.t==LT_STR){
        Str *x=AS_STR(a),*y=AS_STR(b);
        int n=x->len<y->len?x->len:y->len;
        int c=memcmp(x->s,y->s,(size_t)n);
        if(c==0) c = x->len<y->len?-1:(x->len>y->len?1:0);
        return orequal? c<=0 : c<0;
    }
    luc_error("attempt to compare %s with %s",type_name(a),type_name(b));
    return 0;
}
/* Bound method: dot-form hides self; colon-form keeps explicit self */
static int meth_trampoline(LucState *L,int base,int nargs,CFunc *cf){
    if(cf->up[1].t==LT_FUNC){
        /* User override: rebuild frame in place, tail call stays yield-safe */
        Value meth=cf->up[1], self=cf->up[0];   /* Heap-stable across GC */
        int has_self=nargs>0 && val_rawequal(L->stack[base],self);
        if(has_self){
            ensure_stack(L,base+nargs+8);
            for(int i=nargs-1;i>0;i--) L->stack[base+i+1]=L->stack[base+i];
            L->stack[base]=meth; L->stack[base+1]=self;
            return vm_call(L,base,nargs,-1);
        } else {
            ensure_stack(L,base+nargs+16);
            for(int i=nargs-1;i>=0;i--) L->stack[base+i+2]=L->stack[base+i];
            L->stack[base]=meth; L->stack[base+1]=self;
            return vm_call(L,base,nargs+1,-1);
        }
    }
    CFunc *t=(CFunc*)cf->up[1].u.o;
    if(nargs>0 && val_rawequal(L->stack[base],cf->up[0]))
        return t->fn(L,base,nargs,t);   /* Self already explicit: use as-is */
    ensure_stack(L,base+nargs+8);
    for(int i=nargs;i>0;i--) L->stack[base+i]=L->stack[base+i-1];
    L->stack[base]=cf->up[0];
    return t->fn(L,base,nargs+1,t);   /* Results already land at base */
}
static Value bind_method(Value self,Value m){
    CFunc *cf=cfunc_new(meth_trampoline,"method",2);
    cf->up[0]=self; cf->up[1]=m;
    return mkobj(LT_CFUNC,cf);
}

/* Core list remove is by value */
static int f_core_remove(LucState *L,int base,int nargs,CFunc *self){
    (void)self;
    Table *t=checktab(L,base,nargs,0,"remove");
    Value v=AR(1);
    for(int i=0;i<t->alen;i++)
        if(val_rawequal(t->arr[i],v)){ list_removeat(t,i+1); RET(0,mkbool(1)); return 1; }
    RET(0,mkbool(0)); return 1;
}

/* bind=0 is for SELF (obj:m()): the caller passes self itself, so built-in methods are
   returned raw instead of wrapped in a per-call bound-method object. */
static Value vm_index_ex(Value t,Value k,int bind){
    switch(t.t){
        case LT_TABLE: {
            Table *tb=AS_TAB(t);
            Value r=tab_get(tb,k);
            int d=0;
            while(r.t==LT_NIL && tb->meta && d<16){
                Value h=tab_get(tb->meta,MM_INDEX);
                if(h.t==LT_TABLE||h.t==LT_LIST){ tb=AS_TAB(h); r=tab_get(tb,k); d++; }
                else break;
            }
            if(r.t==LT_NIL && k.t==LT_STR && V.tabmeta){
                Value m=tab_get(V.tabmeta,k);
                if(m.t!=LT_NIL) return bind? bind_method(t,m) : m;
            }
            return r;
        }
        case LT_LIST:
            if(k.t==LT_NUM){
                double d=k.u.n;
                if(!isfinite(d) || d!=floor(d)) return NIL;
                if(d < (double)INT_MIN || d > (double)INT_MAX) return NIL;
                int i=(int)d, n=AS_TAB(t)->alen;
                if(i<0) i+=n;
                if(i>=0 && i<n) return AS_TAB(t)->arr[i];
                return NIL;
            }
            if(k.t==LT_STR){
                Value m = V.listcore? tab_get(V.listcore,k) : NIL;
                if(m.t==LT_NIL) m=tab_get(V.listmeta,k);
                if(m.t==LT_NIL) return NIL;
                return bind? bind_method(t,m) : m;
            }
            return tab_get(AS_TAB(t),k);
        case LT_STR:
            if(k.t==LT_NUM){
                double d=k.u.n;
                if(!isfinite(d) || d!=floor(d)) return NIL;
                if(d < (double)INT_MIN || d > (double)INT_MAX) return NIL;
                int i=(int)d, n=AS_STR(t)->len;
                if(i<0) i+=n;
                if(i>=0 && i<n) return strv(AS_STR(t)->s+i,1);
                return NIL;
            }
            if(k.t==LT_STR){
                Value m=tab_get(V.stringlib,k);
                if(m.t==LT_NIL) return NIL;
                return bind? bind_method(t,m) : m;
            }
            return NIL;
        case LT_BUFFER: {
            if(k.t!=LT_STR) return NIL;
            Value m=tab_get(V.bufferlib,k);
            return m.t==LT_NIL? NIL : (bind? bind_method(t,m) : m);
        }
        case LT_FILE: {
            if(k.t!=LT_STR) return NIL;
            Value m=tab_get(V.filelib,k);
            return m.t==LT_NIL? NIL : (bind? bind_method(t,m) : m);
        }
        case LT_SOCKET: {
            if(k.t!=LT_STR) return NIL;
            Value m=V.socklib? tab_get(V.socklib,k) : NIL;
            return m.t==LT_NIL? NIL : (bind? bind_method(t,m) : m);
        }
        default:
            luc_error("attempt to index a %s value",type_name(t));
    }
    return NIL;
}
static Value vm_index(Value t,Value k){ return vm_index_ex(t,k,1); }
static void vm_setindex(Value t,Value k,Value v){
    if(t.t==LT_LIST && k.t==LT_NUM){
        double d=k.u.n;
        if(!isfinite(d) || d!=floor(d)) luc_error("list index is not an integer");
        if(d < (double)INT_MIN || d > (double)INT_MAX) luc_error("list index out of range");
        int i=(int)d, n=AS_TAB(t)->alen;
        if(i<0) i+=n;
        if(i<0 || i>n || i==INT_MAX) luc_error("list index out of range");
        tab_set(AS_TAB(t),mknum((double)(i+1)),v);
        return;
    }
    if(t.t==LT_TABLE||t.t==LT_LIST) tab_set(AS_TAB(t),k,v);
    else luc_error("attempt to index a %s value",type_name(t));
}
int vm_len(Value v){
    switch(v.t){
        case LT_STR: return AS_STR(v)->len;
        case LT_TABLE: {
            Table *t=AS_TAB(v);
            int n=0; Value k=NIL,w;
            while(tab_next(t,k,&k,&w)) n++;
            return n;
        }
        case LT_LIST: return AS_TAB(v)->alen;
        case LT_BUFFER: return AS_BUF(v)->len;
        default: luc_error("attempt to get length of a %s value",type_name(v));
    }
    return 0;
}
int vm_in(Value x,Value c){
    if(c.t==LT_LIST){
        Table *t=AS_TAB(c);
        for(int i=0;i<t->alen;i++) if(val_rawequal(t->arr[i],x)) return 1;
        return 0;
    }
    if(c.t==LT_TABLE){
        Table *t=AS_TAB(c);
        if(x.t==LT_NUM){
            double d=x.u.n;
            if(d==floor(d) && d>=1 && d<=t->alen) return 1;
        }
        for(int i=0;i<t->ecap;i++)
            if(t->ents[i].k.t!=LT_NIL && val_rawequal(t->ents[i].k,x)) return 1;
        return 0;
    }
    if(c.t==LT_STR){
        Str *h=AS_STR(c); Str *n=tostr(x);
        if(n->len==0) return 1;
        if(n->len>h->len) return 0;
        for(int i=0;i+n->len<=h->len;i++)
            if(memcmp(h->s+i,n->s,(size_t)n->len)==0) return 1;
        return 0;
    }
    luc_error("attempt to use 'in' on a %s value",type_name(c));
    return 0;
}

/* Dict dot methods: t.keys(), t.values() */
static int f_dict_keys(LucState *L,int base,int nargs,CFunc *self){
    (void)self; (void)nargs;
    Table *t=checktab(L,base,nargs,0,"keys");
    Table *r=tab_new(1);
    Value k=NIL,v;
    while(tab_next(t,k,&k,&v)) list_push(r,k);
    RET(0,mkobj(LT_LIST,r)); return 1;
}
static int f_dict_values(LucState *L,int base,int nargs,CFunc *self){
    (void)self; (void)nargs;
    Table *t=checktab(L,base,nargs,0,"values");
    Table *r=tab_new(1);
    Value k=NIL,v;
    while(tab_next(t,k,&k,&v)) list_push(r,v);
    RET(0,mkobj(LT_LIST,r)); return 1;
}

/* len(x) replaces Lua '#' */
static int f_core_len(LucState *L,int base,int nargs,CFunc *self){
    (void)self;
    if(nargs<1) luc_error("bad argument #1 to 'len' (value expected)");
    RET(0,mknum((double)vm_len(AR(0)))); return 1;
}

/* pairs/ipairs trap with migration hint */
static int f_lua_trap(LucState *L,int base,int nargs,CFunc *self){
    (void)L; (void)base; (void)nargs;
    if(!strcmp(self->name,"ipairs"))
        luc_error("'ipairs' is Lua syntax - LUC iterates lists with: repeat item, i in list do ... end");
    luc_error("'pairs' is Lua syntax - LUC iterates dicts with: repeat k, v in dict do ... end");
    return 0;
}

/* Superinstructions.  Rewrites the FIRST instruction of a hot sequence in place and
   leaves the rest untouched: the fused op does the whole sequence on its number fast
   path and skips ahead, otherwise it does only the first instruction's work and the
   original next instructions run as before.  Same length, same jump targets, same
   line table.  Runs once per proto, before any frame of it exists (pushframe); a proto
   the JIT compiled keeps its native code (the JIT read the original bytecode first). */
static int op_is_cmp(int op){ return op>=OP_EQ && op<=OP_GE; }
static int op_is_arith4(int op){ return op==OP_ADD||op==OP_SUB||op==OP_MUL||op==OP_DIV; }
static void proto_fuse(Proto *p){
    p->vmopt=1;
    uint32_t *c=p->code; int n=p->ncode;
    for(int i=0;i+1<n;i++){
        uint32_t a=c[i], b=c[i+1];
        int oa=GET_OP(a), ob=GET_OP(b);
        if(oa==OP_LOADK && p->k[GET_Bx(a)].t==LT_NUM){
            int t=GET_A(a);
            int uses = GET_B(b)==t || GET_C(b)==t;
            if(op_is_arith4(ob) && uses){
                c[i]=(a&0x00FFFFFFu)|((uint32_t)OP_LOADKA<<24); i++; continue;
            }
            if(op_is_cmp(ob) && uses && i+2<n && GET_OP(c[i+2])==OP_JMPIFNOT
               && GET_A(c[i+2])==GET_A(b)){
                c[i]=(a&0x00FFFFFFu)|((uint32_t)OP_LOADKC<<24); i++; continue;
            }
        }
        if(oa==OP_LOADK && p->k[GET_Bx(a)].t==LT_STR){
            int t=GET_A(a);
            if(ob==OP_GETTABLE && GET_C(b)==t && GET_B(b)!=t){
                c[i]=(a&0x00FFFFFFu)|((uint32_t)OP_LOADKG<<24); i++; continue;
            }
            if(ob==OP_SETTABLE && GET_B(b)==t && GET_A(b)!=t){
                c[i]=(a&0x00FFFFFFu)|((uint32_t)OP_LOADKS<<24); i++; continue;
            }
        }
        if(op_is_cmp(oa) && ob==OP_JMPIFNOT && GET_A(b)==GET_A(a)){
            c[i]=(a&0x00FFFFFFu)|((uint32_t)(OP_EQJ+(oa-OP_EQ))<<24);
        }
    }
}
static void pushframe(LucState *L,int func,int nargs,int nres){
    Closure *cl=AS_CL(L->stack[func]);
    Proto *p=cl->p; int i,bse;
    if(!p->vmopt) proto_fuse(p);
    if(L->nci>=LUC_MAXCI) luc_error("stack overflow (too much recursion)");
    if(p->isvararg){
        int actual=nargs>p->nparams?nargs:p->nparams;
        ensure_stack(L,func+2+actual+p->maxstack+8);
        for(i=nargs;i<p->nparams;i++) L->stack[func+1+i]=NIL;
        bse=func+1+actual;
        for(i=0;i<p->nparams;i++){ L->stack[bse+i]=L->stack[func+1+i]; L->stack[func+1+i]=NIL; }
        for(i=p->nparams;i<p->maxstack;i++) L->stack[bse+i]=NIL;
    } else {
        int room=nargs>p->maxstack?nargs:p->maxstack;
        if(func+2+room+8 > L->stacksize) ensure_stack(L,func+2+room+8);
        bse=func+1;
        for(i=p->nparams;i<p->maxstack;i++) L->stack[bse+i]=NIL;
        for(i=nargs;i<p->nparams;i++) L->stack[bse+i]=NIL;
    }
    if(L->nci==L->cicap){
        L->cicap*=2;
        L->ci=(CallInfo*)lrealloc(L->ci,sizeof(CallInfo)*(size_t)L->cicap);
    }
    CallInfo *nci=&L->ci[L->nci++];
    nci->cl=cl; nci->func=func; nci->base=bse; nci->nresults=nres; nci->savedpc=p->code;
    L->top=bse+p->maxstack;
}

/* Generic C call; results at `func` */
int vm_call(LucState *L,int func,int nargs,int nres){
    Value f=L->stack[func];
    if(f.t==LT_CFUNC){
        CFunc *cf=AS_CF(f);
        ensure_stack(L,func+nargs+64);
        int save=L->top;
        L->top=func+1+nargs;
        g_cdepth++;
        int n=cf->fn(L,func+1,nargs,cf);
        g_cdepth--;
        for(int i=0;i<n;i++) L->stack[func+i]=L->stack[func+1+i];
        if(nres>=0){ for(int i=n;i<nres;i++) L->stack[func+i]=NIL; n=nres; }
        L->top=save>func+n?save:func+n;
        return n;
    }
    if(f.t==LT_FUNC){
        int jn=luc_jit_call(L,func,nargs,nres);      /* JIT fast path */
        if(jn!=LUC_JIT_FALLBACK) return jn;
        int level=L->nci;
        pushframe(L,func,nargs,nres);
        g_cdepth++;
        vm_execute(L,level);
        g_cdepth--;
        int n=L->top-func;
        if(nres>=0) n=nres;
        return n;
    }
    luc_error("attempt to call a %s value",type_name(f));
    return 0;
}

/* Metatable-lite runtime */

/* Call f(args) for one result. NOTE: may grow stack/frames, refresh base/pc */
static Value meta_callv(LucState *L,Value f,Value *args,int n){
    ensure_stack(L,L->top+n+8);
    int slot=L->top;
    L->stack[slot]=f;
    for(int i=0;i<n;i++) L->stack[slot+1+i]=args[i];
    L->top=slot+n+1;
    vm_call(L,slot,n,1);
    Value r=L->stack[slot];
    L->top=slot;
    return r;
}

/* Find 'ev' metamethod, x then y; 1 with *out on hit */
static int vm_metabin(LucState *L,Value x,Value y,const char *ev,Value *out){
    if(x.t==LT_TABLE && AS_TAB(x)->meta){
        Value f=tab_get(AS_TAB(x)->meta,mkobj(LT_STR,str_fromc(ev)));
        if(f.t==LT_FUNC||f.t==LT_CFUNC){ Value a[2]={x,y}; *out=meta_callv(L,f,a,2); return 1; }
    }
    if(y.t==LT_TABLE && AS_TAB(y)->meta){
        Value f=tab_get(AS_TAB(y)->meta,mkobj(LT_STR,str_fromc(ev)));
        if(f.t==LT_FUNC||f.t==LT_CFUNC){ Value a[2]={x,y}; *out=meta_callv(L,f,a,2); return 1; }
    }
    return 0;
}

/* OP_APPEND check: stock append fast path, override uses generic path */
static Str *g_appendStr=NULL;
static Value g_origAppend;
static void append_cache_init(void){
    g_appendStr=str_fromc("append");
    g_origAppend=tab_get(V.listmeta,mkobj(LT_STR,g_appendStr));
}

/* Fused X[k] <op>= v (0:+,1:-,2:*,3:/); matches unfused behavior */
static void vm_compound(LucState *L,int which,uint32_t *pc,Value tv,Value kv,Value vv){
    static const char *mnames[4]={"__add","__sub","__mul","__div"};
    if(tv.t==LT_LIST && kv.t==LT_NUM && vv.t==LT_NUM){
        double d=kv.u.n;
        if(d>=-2147483648.0 && d<2147483648.0){
            int i=(int)d;
            if((double)i==d){
                Table *tb=AS_TAB(tv); int n=tb->alen;
                if(i<0) i+=n;
                if(i>=0 && i<n && n>0 && tb->arr[n-1].t!=LT_NIL){
                    Value old=tb->arr[i];
                    if(old.t==LT_NUM){
                        double r=which==0?old.u.n+vv.u.n : which==1?old.u.n-vv.u.n :
                                  which==2?old.u.n*vv.u.n : old.u.n/vv.u.n;
                        tb->arr[i]=mknum(r);
                        return;
                    }
                }
            }
        }
    }
    if(tv.t==LT_TABLE && kv.t==LT_STR && vv.t==LT_NUM){
        /* Fast path: numeric field the table holds itself (no __index/__newindex) */
        Entry *e=hash_find_str(AS_TAB(tv),AS_STR(kv));
        if(e && e->v.t==LT_NUM){
            double o=e->v.u.n;
            e->v=mknum(which==0?o+vv.u.n : which==1?o-vv.u.n : which==2?o*vv.u.n : o/vv.u.n);
            return;
        }
    }
    CallInfo *ci=&L->ci[L->nci-1]; Value *base=L->stack+ci->base;
    Value oldv=vm_index(tv,kv);
    if(oldv.t==LT_NIL && tv.t==LT_TABLE && AS_TAB(tv)->meta){
        Value h=tab_get(AS_TAB(tv)->meta,MM_INDEX);
        if(h.t==LT_FUNC||h.t==LT_CFUNC){
            ci->savedpc=pc;
            oldv=meta_callv(L,h,(Value[]){tv,kv},2);
            ci=&L->ci[L->nci-1]; base=L->stack+ci->base;
            L->top=ci->base+ci->cl->p->maxstack;
        }
    }
    Value nv;
    if(oldv.t==LT_NUM && vv.t==LT_NUM){
        double r=which==0?oldv.u.n+vv.u.n : which==1?oldv.u.n-vv.u.n :
                  which==2?oldv.u.n*vv.u.n : oldv.u.n/vv.u.n;
        nv=mknum(r);
    } else if(which==0 && (oldv.t==LT_STR||oldv.t==LT_NUM)&&(vv.t==LT_STR||vv.t==LT_NUM)){
        nv=vm_concat(oldv,vv);
    } else {
        ci->savedpc=pc; Value mr;
        if(vm_metabin(L,oldv,vv,mnames[which],&mr)){
            ci=&L->ci[L->nci-1]; base=L->stack+ci->base; pc=ci->savedpc;
            L->top=ci->base+ci->cl->p->maxstack;
            nv=mr;
        } else if(which==2 && luc_try_bigmul(oldv,vv,L->ci[L->nci-1].cl->p->uses_karatsuba,&mr)){
            nv=mr;
        } else if(which==0) nv=mknum(arith_num(oldv)+arith_num(vv));
        else if(which==1) nv=mknum(arith_num(oldv)-arith_num(vv));
        else if(which==2) nv=mknum(arith_num(oldv)*arith_num(vv));
        else nv=mknum(arith_num(oldv)/arith_num(vv));
    }
    (void)base;
    if(tv.t==LT_TABLE && AS_TAB(tv)->meta){
        Value h=tab_get(AS_TAB(tv)->meta,MM_NEWINDEX);
        if(h.t!=LT_NIL && tab_get(AS_TAB(tv),kv).t==LT_NIL){
            if(h.t==LT_FUNC||h.t==LT_CFUNC){
                L->ci[L->nci-1].savedpc=pc;
                meta_callv(L,h,(Value[]){tv,kv,nv},3);
                L->top=L->ci[L->nci-1].base+L->ci[L->nci-1].cl->p->maxstack;
                return;
            }
            if(h.t==LT_TABLE){ vm_setindex(h,kv,nv); return; }
        }
    }
    vm_setindex(tv,kv,nv);
}

static int vm_slice_index(double value,int len){
    int index;
    if(!isfinite(value)) luc_error("slice indices must be finite");
    if(value>=(double)len) return len;
    if(value<=-(double)len) return 0;
    index=(int)floor(value);
    return index<0?index+len:index;
}

static void vm_execute(LucState *L,int baselevel){
    CallInfo *ci; Closure *cl; Proto *pr; uint32_t *pc; Value *base; Value *K;
    V.cur=L;
#if defined(__GNUC__) || defined(__clang__)
#define VM_LABEL(name) vm_op_##name:
#define VM_NEXT goto vm_dispatch
    /* 256 entries: any byte value that is not an opcode lands on BADOP (no per-op range check) */
    static void *dispatch[256] = {
        &&vm_op_MOVE, &&vm_op_LOADK, &&vm_op_LOADNIL, &&vm_op_LOADBOOL,
        &&vm_op_GETGLOBAL, &&vm_op_SETGLOBAL, &&vm_op_GETUPVAL, &&vm_op_SETUPVAL,
        &&vm_op_GETTABLE, &&vm_op_SETTABLE, &&vm_op_NEWTABLE, &&vm_op_SETLIST,
        &&vm_op_SELF, &&vm_op_ADD, &&vm_op_SUB, &&vm_op_MUL, &&vm_op_DIV,
        &&vm_op_MOD, &&vm_op_POW, &&vm_op_UNM, &&vm_op_NOT, &&vm_op_LEN,
        &&vm_op_CONCAT, &&vm_op_EQ, &&vm_op_NE, &&vm_op_LT, &&vm_op_LE,
        &&vm_op_GT, &&vm_op_GE, &&vm_op_IN, &&vm_op_JMP, &&vm_op_JMPIF,
        &&vm_op_JMPIFNOT, &&vm_op_CALL, &&vm_op_RETURN, &&vm_op_CLOSURE,
        &&vm_op_VARARG, &&vm_op_CLOSE, &&vm_op_FORPREP, &&vm_op_FORLOOP,
        &&vm_op_TFORLOOP, &&vm_op_SLICE, &&vm_op_NEXT, &&vm_op_APPEND,
        &&vm_op_ADDEQ, &&vm_op_SUBEQ, &&vm_op_MULEQ, &&vm_op_DIVEQ,
        &&vm_op_LOADKA, &&vm_op_LOADKC,
        &&vm_op_EQJ, &&vm_op_NEJ, &&vm_op_LTJ, &&vm_op_LEJ, &&vm_op_GTJ, &&vm_op_GEJ,
        &&vm_op_LOADKG, &&vm_op_LOADKS,
        [OP_COUNT ... 255] = &&vm_op_BADOP
    };
#define VM_OPS_LISTED 58
    typedef char vm_dispatch_covers_all_ops[(OP_COUNT==VM_OPS_LISTED)?1:-1] __attribute__((unused));
#else
#define VM_LABEL(name) case OP_##name:
#define VM_NEXT break
#endif
/* After anything that can run Luc code (metamethods, callbacks), the frame array and the
   value stack may have been reallocated: re-derive the cached pointers. */
#define VM_RELOAD() do{ ci=&L->ci[L->nci-1]; base=L->stack+ci->base; }while(0)
/* GC safe point: every live value is in a register/stack slot at this moment. Used after ops
   that allocate strings, so string-only loops are collected too (not just table allocs). */
#define VM_GCCHECK() do{ if(V.nalloc>V.gcthresh){ ci->savedpc=pc; gc_collect(); } }while(0)
 reentry:
    ci=&L->ci[L->nci-1];
    cl=ci->cl; pr=cl->p; pc=ci->savedpc; base=L->stack+ci->base; K=pr->k;
    L->cursource=pr->source;
    for(;;){
#if defined(__GNUC__) || defined(__clang__)
    vm_dispatch:
        ;
#endif
        uint32_t ins=*pc++;
        int A=GET_A(ins);
        ci->savedpc=pc;   /* error lines are derived from this (luc_curline) */
#if defined(__GNUC__) || defined(__clang__)
        goto *dispatch[GET_OP(ins)];
    vm_op_BADOP:
        luc_error("bad opcode %d",GET_OP(ins));
#else
        switch(GET_OP(ins)){
#endif
        VM_LABEL(MOVE)     { base[A]=base[GET_B(ins)]; } VM_NEXT;
        VM_LABEL(LOADK)    { base[A]=K[GET_Bx(ins)]; } VM_NEXT;
        VM_LABEL(LOADNIL)  { base[A]=NIL; } VM_NEXT;
        VM_LABEL(LOADBOOL) { base[A]=mkbool(GET_B(ins)); } VM_NEXT;
        VM_LABEL(GETGLOBAL) { base[A]=tab_get(V.globals,K[GET_Bx(ins)]); } VM_NEXT;
        VM_LABEL(SETGLOBAL) { tab_set(V.globals,K[GET_Bx(ins)],base[A]); } VM_NEXT;
        VM_LABEL(GETUPVAL) { base[A]=*UPVAL_PTR(cl->up[GET_B(ins)]); } VM_NEXT;
        VM_LABEL(SETUPVAL) { *UPVAL_PTR(cl->up[GET_B(ins)])=base[A]; } VM_NEXT;
        VM_LABEL(GETTABLE) {
            Value tv=base[GET_B(ins)], kv=base[GET_C(ins)];
            if(tv.t==LT_LIST && kv.t==LT_NUM){
                /* Fast path: in-range int key, else generic vm_index */
                double d=kv.u.n;
                if(d>=-2147483648.0 && d<2147483648.0){
                    int i=(int)d;
                    if((double)i==d){
                        Table *tb=AS_TAB(tv); int n=tb->alen;
                        if(i<0) i+=n;
                        if(i>=0 && i<n){ base[A]=tb->arr[i]; VM_NEXT; }
                    }
                }
            }
            if(tv.t==LT_TABLE && kv.t==LT_STR){
                /* Fast path: field that the table holds itself */
                Entry *e=hash_find_str(AS_TAB(tv),AS_STR(kv));
                if(e && e->v.t!=LT_NIL){ base[A]=e->v; VM_NEXT; }
            }
            Value r=vm_index(tv,kv);
            if(r.t==LT_NIL && tv.t==LT_TABLE && AS_TAB(tv)->meta){
                Value h=tab_get(AS_TAB(tv)->meta,MM_INDEX);
                if(h.t==LT_FUNC||h.t==LT_CFUNC){
                    ci->savedpc=pc;
                    r=meta_callv(L,h,(Value[]){tv,kv},2);
                    ci=&L->ci[L->nci-1]; base=L->stack+ci->base; pc=ci->savedpc;
                    L->top=ci->base+pr->maxstack;
                }
            }
            base[A]=r;
        } VM_NEXT;
        VM_LABEL(SETTABLE) {
            Value tv=base[A], kv=base[GET_B(ins)], vv=base[GET_C(ins)];
            if(tv.t==LT_LIST && kv.t==LT_NUM && vv.t!=LT_NIL){
                /* Fast path: in-bounds non-nil store, else generic path */
                double d=kv.u.n;
                if(d>=-2147483648.0 && d<2147483648.0){
                    int i=(int)d;
                    if((double)i==d){
                        Table *tb=AS_TAB(tv); int n=tb->alen;
                        if(i<0) i+=n;
                        if(i>=0 && i<n && n>0 && tb->arr[n-1].t!=LT_NIL){
                            tb->arr[i]=vv; VM_NEXT;
                        }
                    }
                }
            }
            if(tv.t==LT_TABLE && kv.t==LT_STR && vv.t!=LT_NIL){
                /* Fast path: overwrite a field the table already holds (never __newindex) */
                Entry *e=hash_find_str(AS_TAB(tv),AS_STR(kv));
                if(e && e->v.t!=LT_NIL){ e->v=vv; VM_NEXT; }
            }
            if(tv.t==LT_TABLE && AS_TAB(tv)->meta){
                /* __newindex: only for keys the table does not hold itself */
                Value h=tab_get(AS_TAB(tv)->meta,MM_NEWINDEX);
                if(h.t!=LT_NIL && tab_get(AS_TAB(tv),kv).t==LT_NIL){
                    if(h.t==LT_FUNC||h.t==LT_CFUNC){
                        ci->savedpc=pc;
                        meta_callv(L,h,(Value[]){tv,kv,vv},3);
                        ci=&L->ci[L->nci-1]; base=L->stack+ci->base; pc=ci->savedpc;
                        L->top=ci->base+pr->maxstack;
                        VM_NEXT;
                    }
                    if(h.t==LT_TABLE){ vm_setindex(h,kv,vv); VM_NEXT; }
                }
            }
            vm_setindex(base[A],base[GET_B(ins)],base[GET_C(ins)]);
        } VM_NEXT;
        VM_LABEL(NEWTABLE) {
            if(V.nalloc>V.gcthresh){ ci->savedpc=pc; gc_collect(); }
            base[A]=mkobj(GET_B(ins)?LT_LIST:LT_TABLE,tab_new(GET_B(ins)));
        } VM_NEXT;
        VM_LABEL(SETLIST) {
            int b=GET_B(ins), c=GET_C(ins);
            int n = b? b : (int)(L->top-(ci->base+A+1));
            Table *t=AS_TAB(base[A]);
            for(int i=0;i<n;i++) tab_set(t,mknum((double)(c+i)),base[A+1+i]);
            L->top=ci->base+pr->maxstack;
        } VM_NEXT;
        VM_LABEL(SELF) {
            int rb=GET_B(ins);
            base[A+1]=base[rb];
            Value tv=base[rb], kv=base[GET_C(ins)];
            Value r=vm_index_ex(tv,kv,0);
            if(r.t==LT_NIL && tv.t==LT_TABLE && AS_TAB(tv)->meta){
                Value h=tab_get(AS_TAB(tv)->meta,MM_INDEX);
                if(h.t==LT_FUNC||h.t==LT_CFUNC){
                    ci->savedpc=pc;
                    r=meta_callv(L,h,(Value[]){tv,kv},2);
                    ci=&L->ci[L->nci-1]; base=L->stack+ci->base; pc=ci->savedpc;
                    L->top=ci->base+pr->maxstack;
                }
            }
            base[A]=r;
        } VM_NEXT;
        VM_LABEL(ADD) {
            Value x=base[GET_B(ins)], y=base[GET_C(ins)];
            if(x.t==LT_NUM && y.t==LT_NUM){ base[A]=mknum(x.u.n+y.u.n); VM_NEXT; }
            if((x.t==LT_STR||x.t==LT_NUM)&&(y.t==LT_STR||y.t==LT_NUM)){ base[A]=vm_concat(x,y); VM_GCCHECK(); VM_NEXT; }
            Value mr; ci->savedpc=pc;
            if(vm_metabin(L,x,y,"__add",&mr)){
                ci=&L->ci[L->nci-1]; base=L->stack+ci->base; pc=ci->savedpc;
                L->top=ci->base+pr->maxstack;
                base[A]=mr; VM_NEXT;
            }
            base[A]=mknum(arith_num(x)+arith_num(y));
        } VM_NEXT;
        VM_LABEL(SUB) {
            Value x=base[GET_B(ins)], y=base[GET_C(ins)];
            if(x.t==LT_NUM && y.t==LT_NUM){ base[A]=mknum(x.u.n-y.u.n); VM_NEXT; }
            Value mr; ci->savedpc=pc;
            if(vm_metabin(L,x,y,"__sub",&mr)){
                ci=&L->ci[L->nci-1]; base=L->stack+ci->base; pc=ci->savedpc;
                L->top=ci->base+pr->maxstack;
                base[A]=mr; VM_NEXT;
            }
            base[A]=mknum(arith_num(x)-arith_num(y));
        } VM_NEXT;
        VM_LABEL(MUL) {
            Value x=base[GET_B(ins)], y=base[GET_C(ins)];
            if(x.t==LT_NUM && y.t==LT_NUM){ base[A]=mknum(x.u.n*y.u.n); VM_NEXT; }
            Value mr; ci->savedpc=pc;
            if(vm_metabin(L,x,y,"__mul",&mr)){
                ci=&L->ci[L->nci-1]; base=L->stack+ci->base; pc=ci->savedpc;
                L->top=ci->base+pr->maxstack;
                base[A]=mr; VM_NEXT;
            }
            /* Exact big-int * for large int strings or !karatsuba */
            if(luc_try_bigmul(x,y,pr->uses_karatsuba,&mr)){ base[A]=mr; VM_NEXT; }
            base[A]=mknum(arith_num(x)*arith_num(y));
        } VM_NEXT;
        VM_LABEL(DIV) {
            Value x=base[GET_B(ins)], y=base[GET_C(ins)];
            if(x.t==LT_NUM && y.t==LT_NUM){ base[A]=mknum(x.u.n/y.u.n); VM_NEXT; }
            Value mr; ci->savedpc=pc;
            if(vm_metabin(L,x,y,"__div",&mr)){
                ci=&L->ci[L->nci-1]; base=L->stack+ci->base; pc=ci->savedpc;
                L->top=ci->base+pr->maxstack;
                base[A]=mr; VM_NEXT;
            }
            base[A]=mknum(arith_num(x)/arith_num(y));
        } VM_NEXT;
        VM_LABEL(MOD) {
            Value x=base[GET_B(ins)], y=base[GET_C(ins)];
            if(x.t==LT_NUM && y.t==LT_NUM)
                base[A]=mknum(x.u.n-floor(x.u.n/y.u.n)*y.u.n);
            else {
                double xn=arith_num(x), yn=arith_num(y);
                base[A]=mknum(xn-floor(xn/yn)*yn);
            }
        } VM_NEXT;
        VM_LABEL(POW) {
            Value x=base[GET_B(ins)], y=base[GET_C(ins)];
            if(x.t!=LT_NUM || y.t!=LT_NUM){
                Value mr; ci->savedpc=pc;
                if(vm_metabin(L,x,y,"__pow",&mr)){
                    ci=&L->ci[L->nci-1]; base=L->stack+ci->base; pc=ci->savedpc;
                    L->top=ci->base+pr->maxstack;
                    base[A]=mr; VM_NEXT;
                }
            }
            base[A]=mknum(pow(arith_num(x),arith_num(y)));
        } VM_NEXT;
        VM_LABEL(UNM) {
            Value x=base[GET_B(ins)];
            if(x.t==LT_NUM){ base[A]=mknum(-x.u.n); VM_NEXT; }
            if(x.t==LT_TABLE && AS_TAB(x)->meta){
                Value mr; ci->savedpc=pc;
                if(vm_metabin(L,x,x,"__unm",&mr)){
                    ci=&L->ci[L->nci-1]; base=L->stack+ci->base; pc=ci->savedpc;
                    L->top=ci->base+pr->maxstack;
                    base[A]=mr; VM_NEXT;
                }
            }
            base[A]=mknum(-arith_num(x));
        } VM_NEXT;
        VM_LABEL(NOT) { base[A]=mkbool(!truthy(base[GET_B(ins)])); } VM_NEXT;
        VM_LABEL(LEN) { base[A]=mknum((double)vm_len(base[GET_B(ins)])); } VM_NEXT;
        VM_LABEL(CONCAT) {
            Value x=base[GET_B(ins)], y=base[GET_C(ins)];
            if(x.t==LT_STR&&y.t==LT_STR){ base[A]=vm_concat(x,y); VM_GCCHECK(); VM_NEXT; }
            ci->savedpc=pc;
            Value r=vm_concat(x,y);          /* __tostring may run code: reload frame */
            VM_RELOAD();
            base[A]=r;
            VM_GCCHECK();
        } VM_NEXT;
/* number/number compares inline; everything else through the generic helpers */
#define VM_NUMCMP(expr,slow) do{ Value x=base[GET_B(ins)], y=base[GET_C(ins)]; \
            base[A]=mkbool((x.t==LT_NUM&&y.t==LT_NUM)? (expr) : (slow)); }while(0)
        VM_LABEL(EQ) { VM_NUMCMP(x.u.n==y.u.n, val_rawequal(x,y)); } VM_NEXT;
        VM_LABEL(NE) { VM_NUMCMP(x.u.n!=y.u.n, !val_rawequal(x,y)); } VM_NEXT;
        VM_LABEL(LT) { VM_NUMCMP(x.u.n<y.u.n,  vm_lessthan(x,y,0)); } VM_NEXT;
        VM_LABEL(LE) { VM_NUMCMP(x.u.n<=y.u.n, vm_lessthan(x,y,1)); } VM_NEXT;
        VM_LABEL(GT) { VM_NUMCMP(x.u.n>y.u.n,  vm_lessthan(y,x,0)); } VM_NEXT;
        VM_LABEL(GE) { VM_NUMCMP(x.u.n>=y.u.n, vm_lessthan(y,x,1)); } VM_NEXT;
#undef VM_NUMCMP
        VM_LABEL(IN) { base[A]=mkbool(vm_in(base[GET_B(ins)],base[GET_C(ins)])); } VM_NEXT;
        VM_LABEL(JMP) { pc+=GET_sBx(ins); } VM_NEXT;
        VM_LABEL(JMPIF) { if(truthy(base[A])) pc+=GET_sBx(ins); } VM_NEXT;
        VM_LABEL(JMPIFNOT) { if(!truthy(base[A])) pc+=GET_sBx(ins); } VM_NEXT;
        VM_LABEL(CLOSE) { close_upvals(L,ci->base+A); } VM_NEXT;
        VM_LABEL(VARARG) {
            int b=GET_B(ins);
            int vabase=ci->func+1+pr->nparams;
            int nva=ci->base-vabase; if(nva<0) nva=0;
            if(b==0){
                ensure_stack(L,ci->base+A+nva+2);
                base=L->stack+ci->base;
                for(int i=0;i<nva;i++) base[A+i]=L->stack[vabase+i];
                L->top=ci->base+A+nva;
            } else {
                for(int i=0;i<b-1;i++) base[A+i]= i<nva? L->stack[vabase+i] : NIL;
            }
        } VM_NEXT;
        VM_LABEL(CLOSURE) {
            if(V.nalloc>V.gcthresh){ ci->savedpc=pc; gc_collect(); }
            Proto *np=pr->p[GET_Bx(ins)];
            Closure *nc=closure_new(np);
            for(int i=0;i<np->nup;i++){
                if(np->upvals[i].instack) nc->up[i]=find_upval(L,ci->base+np->upvals[i].idx);
                else nc->up[i]=cl->up[np->upvals[i].idx];
            }
            base[A]=mkobj(LT_FUNC,nc);
        } VM_NEXT;
        VM_LABEL(CALL) {
            int b=GET_B(ins), c=GET_C(ins);
            int func=ci->base+A;
            int na = b? b-1 : (int)(L->top-(func+1));
            int nres = c? c-1 : -1;
            Value f=L->stack[func];
            if(f.t==LT_FUNC && AS_CL(f)->p->nojit){
                /* Fast path: LUC closure the JIT declined -> straight to a new frame */
                ci->savedpc=pc;
                pushframe(L,func,na,nres);
                goto reentry;
            }
            if(f.t==LT_TABLE){
                Table *mtb=AS_TAB(f)->meta;
                Value hf = mtb? tab_get(mtb,MM_CALL) : NIL;
                if(hf.t==LT_FUNC||hf.t==LT_CFUNC){
                    ci->savedpc=pc;
                    ensure_stack(L,func+na+64);
                    base=L->stack+ci->base;
                    for(int i=na;i>0;i--) L->stack[func+1+i]=L->stack[func+i];
                    L->stack[func+1]=f;
                    L->stack[func]=hf;
                    f=hf; na=na+1;
                } else luc_error("attempt to call a %s value",type_name(f));
            }
            if(f.t==LT_CFUNC && AS_CF(f)->fn==meth_trampoline &&
               AS_CF(f)->up[1].t==LT_FUNC){
                /* Bound LUC closure: direct call, no C frame, stays yield-safe */
                CFunc *tr=AS_CF(f);
                Value meth=tr->up[1], self=tr->up[0];
                int has_self=na>0 && val_rawequal(L->stack[func+1],self);
                ci->savedpc=pc;
                if(has_self){
                    /* Args home, only callee slot needs method */
                    ensure_stack(L,func+na+8);
                    L->stack[func]=meth;
                    pushframe(L,func,na,nres);
                } else {
                    /* Shift args only, never callee slot */
                    ensure_stack(L,func+na+16);
                    for(int i=na;i>=1;i--) L->stack[func+i+1]=L->stack[func+i];
                    L->stack[func]=meth; L->stack[func+1]=self;
                    pushframe(L,func,na+1,nres);
                }
                goto reentry;
            }
            if(f.t==LT_CFUNC){
                CFunc *cf=AS_CF(f);
                ci->savedpc=pc; L->yield_A=A; L->yield_C=nres;
                ensure_stack(L,func+na+64);
                L->top=func+1+na;
                int n=cf->fn(L,func+1,na,cf);
                ci=&L->ci[L->nci-1];          /* the C function may have grown the frame array */
                for(int i=0;i<n;i++) L->stack[func+i]=L->stack[func+1+i];
                if(nres>=0){ for(int i=n;i<nres;i++) L->stack[func+i]=NIL; }
                base=L->stack+ci->base;
                L->top = (nres<0)? func+n : ci->base+pr->maxstack;
                VM_GCCHECK();                 /* C functions allocate (strings, lists...) */
            } else if(f.t==LT_FUNC){
                ci->savedpc=pc;
                int jn= AS_CL(f)->p->nojit? LUC_JIT_FALLBACK : luc_jit_call(L,func,na,nres);
                if(jn!=LUC_JIT_FALLBACK){
                    ci=&L->ci[L->nci-1];      /* frames and stack may have moved */
                    base=L->stack+ci->base;
                    L->top = (nres<0)? func+jn : ci->base+pr->maxstack;
                } else {
                    pushframe(L,func,na,nres);
                    goto reentry;
                }
            } else luc_error("attempt to call a %s value",type_name(f));
        } VM_NEXT;
        VM_LABEL(APPEND) {
            /* Fused append: A=self, B=arg count, C=nres as CALL */
            int b=GET_B(ins), c=GET_C(ins);
            int n = b? b : (int)(L->top-(ci->base+A+1));
            int nres = c? c-1 : -1;
            Value self=base[A];
            if(self.t==LT_LIST &&
               val_rawequal(tab_get(V.listmeta,mkobj(LT_STR,g_appendStr)),g_origAppend)){
                /* Stock append: direct push, no alloc or error */
                Table *t=AS_TAB(self);
                for(int i=0;i<n;i++) list_push(t,base[A+1+i]);
                base[A]=self;
                if(nres>=0){ for(int i=1;i<nres;i++) base[A+i]=NIL; L->top=ci->base+pr->maxstack; }
                else L->top=ci->base+A+1;
                VM_NEXT;
            }
            /* Generic append: callee runs in place at A, tail-safe; self parked above top */
            ci->savedpc=pc; L->yield_A=A; L->yield_C=nres;
            ensure_stack(L,L->top+2*n+16);
            base=L->stack+ci->base;
            Value kv=mkobj(LT_STR,g_appendStr);
            Value m=vm_index(base[A],kv);
            if(m.t==LT_NIL && base[A].t==LT_TABLE && AS_TAB(base[A])->meta){
                Value h=tab_get(AS_TAB(base[A])->meta,MM_INDEX);
                if(h.t==LT_FUNC||h.t==LT_CFUNC){
                    m=meta_callv(L,h,(Value[]){base[A],kv},2);
                    ci=&L->ci[L->nci-1]; base=L->stack+ci->base; pc=ci->savedpc;
                    L->top=ci->base+pr->maxstack;
                }
            }
            int got, nargs=n, plain=1;
            if(m.t==LT_TABLE){
                Table *mtb=AS_TAB(m)->meta;
                Value hf=mtb?tab_get(mtb,MM_CALL):NIL;
                if(hf.t==LT_FUNC||hf.t==LT_CFUNC){
                    /* Shift [A..A+n] right: [A]=hf [A+1]=m */
                    for(int i=n;i>=0;i--) base[A+i+1]=base[A+i];
                    base[A]=hf; nargs=n+1; plain=0;
                }
            }
            if(plain){
                /* Park self above top, method at A */
                int keep=L->top;
                L->stack[keep]=base[A];
                L->top=keep+1;
                base[A]=m;
            }
            got=vm_call(L,ci->base+A,nargs,nres);
            ci=&L->ci[L->nci-1];   /* vm_call may grow frames */
            base=L->stack+ci->base;   /* ...and move the stack */
            L->top=nres>=0?ci->base+pr->maxstack:ci->base+A+got;
        } VM_NEXT;
        VM_LABEL(LOADKA) {
            Value k=K[GET_Bx(ins)];
            base[A]=k;
            uint32_t nx=*pc;
            Value x=base[GET_B(nx)], y=base[GET_C(nx)];
            if(x.t==LT_NUM && y.t==LT_NUM){
                double r;
                switch(GET_OP(nx)){
                    case OP_ADD: r=x.u.n+y.u.n; break;
                    case OP_SUB: r=x.u.n-y.u.n; break;
                    case OP_MUL: r=x.u.n*y.u.n; break;
                    default:     r=x.u.n/y.u.n; break;
                }
                base[GET_A(nx)]=mknum(r);
                pc++;
            }
        } VM_NEXT;
        VM_LABEL(LOADKC) {
            Value k=K[GET_Bx(ins)];
            base[A]=k;
            uint32_t nx=pc[0];
            Value x=base[GET_B(nx)], y=base[GET_C(nx)];
            if(x.t==LT_NUM && y.t==LT_NUM){
                int c;
                switch(GET_OP(nx)){
                    case OP_EQ: c=x.u.n==y.u.n; break;
                    case OP_NE: c=x.u.n!=y.u.n; break;
                    case OP_LT: c=x.u.n<y.u.n;  break;
                    case OP_LE: c=x.u.n<=y.u.n; break;
                    case OP_GT: c=x.u.n>y.u.n;  break;
                    default:    c=x.u.n>=y.u.n; break;
                }
                base[GET_A(nx)]=mkbool(c);
                uint32_t jx=pc[1];
                pc+=2;
                if(!c) pc+=GET_sBx(jx);
            }
        } VM_NEXT;
        VM_LABEL(LOADKG) {
            Value k=K[GET_Bx(ins)];
            base[A]=k;
            uint32_t nx=*pc;
            Value tv=base[GET_B(nx)];
            if(tv.t==LT_TABLE){
                Entry *e=hash_find_str(AS_TAB(tv),AS_STR(k));
                if(e && e->v.t!=LT_NIL){ base[GET_A(nx)]=e->v; pc++; }
            }
        } VM_NEXT;
        VM_LABEL(LOADKS) {
            Value k=K[GET_Bx(ins)];
            base[A]=k;
            uint32_t nx=*pc;
            Value tv=base[GET_A(nx)], vv=base[GET_C(nx)];
            if(tv.t==LT_TABLE && vv.t!=LT_NIL){
                Entry *e=hash_find_str(AS_TAB(tv),AS_STR(k));
                if(e && e->v.t!=LT_NIL){ e->v=vv; pc++; }
            }
        } VM_NEXT;
#define VM_CMPJ(expr,slow) do{ Value x=base[GET_B(ins)], y=base[GET_C(ins)]; \
            int c_=(x.t==LT_NUM&&y.t==LT_NUM)? (expr) : (slow); \
            base[A]=mkbool(c_); uint32_t jx_=*pc++; if(!c_) pc+=GET_sBx(jx_); }while(0)
        VM_LABEL(EQJ) { VM_CMPJ(x.u.n==y.u.n, val_rawequal(x,y)); } VM_NEXT;
        VM_LABEL(NEJ) { VM_CMPJ(x.u.n!=y.u.n, !val_rawequal(x,y)); } VM_NEXT;
        VM_LABEL(LTJ) { VM_CMPJ(x.u.n<y.u.n,  vm_lessthan(x,y,0)); } VM_NEXT;
        VM_LABEL(LEJ) { VM_CMPJ(x.u.n<=y.u.n, vm_lessthan(x,y,1)); } VM_NEXT;
        VM_LABEL(GTJ) { VM_CMPJ(x.u.n>y.u.n,  vm_lessthan(y,x,0)); } VM_NEXT;
        VM_LABEL(GEJ) { VM_CMPJ(x.u.n>=y.u.n, vm_lessthan(y,x,1)); } VM_NEXT;
/* t.name op= number on a numeric field the table holds itself: no call, no metamethods */
#define VM_FIELDOP(OPC) do{ Value tv_=base[A], kv_=base[GET_B(ins)], vv_=base[GET_C(ins)]; \
            if(tv_.t==LT_TABLE && kv_.t==LT_STR && vv_.t==LT_NUM){ \
                Entry *e_=hash_find_str(AS_TAB(tv_),AS_STR(kv_)); \
                if(e_ && e_->v.t==LT_NUM){ e_->v.u.n = e_->v.u.n OPC vv_.u.n; VM_NEXT; } } }while(0)
        VM_LABEL(ADDEQ) { VM_FIELDOP(+); vm_compound(L,0,pc,base[A],base[GET_B(ins)],base[GET_C(ins)]); VM_RELOAD(); } VM_NEXT;
        VM_LABEL(SUBEQ) { VM_FIELDOP(-); vm_compound(L,1,pc,base[A],base[GET_B(ins)],base[GET_C(ins)]); VM_RELOAD(); } VM_NEXT;
        VM_LABEL(MULEQ) { VM_FIELDOP(*); vm_compound(L,2,pc,base[A],base[GET_B(ins)],base[GET_C(ins)]); VM_RELOAD(); } VM_NEXT;
        VM_LABEL(DIVEQ) { VM_FIELDOP(/); vm_compound(L,3,pc,base[A],base[GET_B(ins)],base[GET_C(ins)]); VM_RELOAD(); } VM_NEXT;
        VM_LABEL(RETURN) {
            int b=GET_B(ins);
            int n = b? b-1 : (int)(L->top-(ci->base+A));
            if(L->openupv) close_upvals(L,ci->base);
            int func=ci->func, want=ci->nresults;
            for(int i=0;i<n;i++) L->stack[func+i]=base[A+i];
            L->nci--;
            if(want>=0){ for(int i=n;i<want;i++) L->stack[func+i]=NIL; L->top=func+want; }
            else L->top=func+n;
            if(L->nci<=baselevel){ L->curline=pr->lines[(int)(pc-1-pr->code)]; L->cursource=pr->source; return; }
            ci=&L->ci[L->nci-1];
            cl=ci->cl; pr=cl->p; pc=ci->savedpc; base=L->stack+ci->base; K=pr->k;
            L->cursource=pr->source;
            if(want>=0) L->top=ci->base+pr->maxstack;
        } VM_NEXT;
        VM_LABEL(FORPREP) {
/* Start at the requested index and stop before the exclusive limit. */
            double st=arith_num(base[A]), tg=arith_num(base[A+1]);
            double start=arith_num(base[A+2]);
            if(st==0) luc_error("repeat: step cannot be zero");
            base[A]=mknum(start-st);
            base[A+1]=mknum(tg);
            base[A+2]=mknum(st);
            pc+=GET_sBx(ins);
        } VM_NEXT;
        VM_LABEL(FORLOOP) {
            double idx=base[A].u.n+base[A+2].u.n;
            double lim=base[A+1].u.n, st=base[A+2].u.n;
            if(st>0? idx<lim : idx>lim){
                base[A]=mknum(idx); base[A+3]=mknum(idx);
                pc+=GET_sBx(ins);
            }
        } VM_NEXT;
        VM_LABEL(TFORLOOP) {
            int nvars=GET_C(ins);
            int cb=ci->base+A+3;
            ensure_stack(L,cb+nvars+8);
            base=L->stack+ci->base;
            L->stack[cb]=base[A]; L->stack[cb+1]=base[A+1]; L->stack[cb+2]=base[A+2];
            ci->savedpc=pc;
            vm_call(L,cb,2,nvars);
            ci=&L->ci[L->nci-1];
            base=L->stack+ci->base;
            L->top=ci->base+pr->maxstack;
            if(L->stack[cb].t!=LT_NIL) base[A+2]=L->stack[cb];
            else pc++;
            for(int i=0;i<nvars;i++) base[A+3+i]=L->stack[cb+i];
        } VM_NEXT;
        VM_LABEL(SLICE) {
            Value tv=base[GET_B(ins)], sv=base[GET_C(ins)], ev=base[GET_C(ins)+1];
            int len;
            if(tv.t==LT_LIST) len=AS_TAB(tv)->alen;
            else if(tv.t==LT_STR) len=AS_STR(tv)->len;
            else { luc_error("cannot slice a %s value",type_name(tv)); len=0; }
            int st,en;
            if(sv.t==LT_NIL) st=0;
            else if(sv.t==LT_NUM) st=vm_slice_index(sv.u.n,len);
            else { luc_error("slice indices must be numbers"); st=0; }
            if(ev.t==LT_NIL) en=len;
            else if(ev.t==LT_NUM) en=vm_slice_index(ev.u.n,len);
            else { luc_error("slice indices must be numbers"); en=len; }
            if(en<st) en=st;
            if(tv.t==LT_LIST){
                if(V.nalloc>V.gcthresh){ ci->savedpc=pc; gc_collect(); }
                Table *r=tab_new(1);
                for(int i=st;i<en;i++) list_push(r,AS_TAB(tv)->arr[i]);
                base[A]=mkobj(LT_LIST,r);
            } else {
                Str *s=AS_STR(tv);
                base[A]=strv(s->s+st,en-st);
            }
        } VM_NEXT;
        VM_LABEL(NEXT) {
/* NEXT: in target/state, out value/index or key/value */
            Value tv=base[A], st=base[A+1];
            if(tv.t==LT_LIST||tv.t==LT_STR){
                int len=tv.t==LT_LIST? AS_TAB(tv)->alen : AS_STR(tv)->len;
                int idx;
                if(st.t==LT_NIL) idx=0;
                else if(st.t==LT_NUM) idx=(int)st.u.n+1;
                else { luc_error("invalid iteration state"); idx=0; }
                if(idx<len){
                    base[A+1]=mknum((double)idx);
                    if(tv.t==LT_LIST) base[A+2]=AS_TAB(tv)->arr[idx];
                    else { Str *s=AS_STR(tv); base[A+2]=strv(s->s+idx,1); }
                    base[A+3]=mknum((double)idx);
                } else pc++;
            } else if(tv.t==LT_TABLE){
                Value k,v;
                if(tab_next(AS_TAB(tv),st,&k,&v)){
                    base[A+1]=k; base[A+2]=k; base[A+3]=v;
                } else pc++;
            } else luc_error("cannot iterate a %s value",type_name(tv));
        } VM_NEXT;
#if !defined(__GNUC__) && !defined(__clang__)
        default: luc_error("bad opcode %d",GET_OP(ins));
#endif
    }
#undef VM_LABEL
#undef VM_NEXT
#undef VM_RELOAD
#undef VM_GCCHECK
}

/* Coroutines and scheduler */

int co_resume(LucState *co,Value *args,int nargs,Value *res,int *nres){
    if(co->status==CO_DEAD){ V.errval=mkobj(LT_STR,str_fromc("cannot resume dead coroutine")); return 1; }
    if(co->status==CO_RUNNING||co->status==CO_NORMAL){
        V.errval=mkobj(LT_STR,str_fromc("cannot resume non-suspended coroutine")); return 1; }
    LucState *prev=V.cur;
    volatile int rc=0;
    YieldPt yp; yp.prev=g_yp; yp.co=co; yp.cdepth=g_cdepth; g_yp=&yp;
    ErrJmp ej; ej.prev=V.errjmp; V.errjmp=&ej;
    co->resumer=prev;
    V.cur=co; co->status=CO_RUNNING;
    if(prev) prev->status=CO_NORMAL;
    if(setjmp(yp.jb)==0){
        if(setjmp(ej.jb)==0){
            if(co->status==CO_RUNNING && co->nci==0){
/* First start: func already at stack[0] */
                ensure_stack(co,nargs+8);
                for(int i=0;i<nargs;i++) co->stack[1+i]=args[i];
                Value f=co->stack[0];
                if(f.t==LT_FUNC){
                    pushframe(co,0,nargs,-1);
                    vm_execute(co,0);
                } else {
                    int n=vm_call(co,0,nargs,-1);
                    co->top=n;
                }
            } else {
                CallInfo *ci=&co->ci[co->nci-1];
                int dst=ci->base+co->yield_A;
                ensure_stack(co,dst+nargs+8);
                int want=co->yield_C;
                if(want<0){ for(int i=0;i<nargs;i++) co->stack[dst+i]=args[i]; co->top=dst+nargs; }
                else {
                    for(int i=0;i<want;i++) co->stack[dst+i]= i<nargs? args[i] : NIL;
                    co->top=ci->base+ci->cl->p->maxstack;
                }
                vm_execute(co,0);
            }
            co->status=CO_DEAD;
            int n=co->top; if(n>32) n=32;
            for(int i=0;i<n;i++) res[i]=co->stack[i];
            *nres=n; rc=0;
        } else { co->status=CO_DEAD; rc=1; }
    } else {
        co->status=CO_SUSPENDED;
        int n=co->nyield; if(n>32) n=32;
        for(int i=0;i<n;i++) res[i]=co->stack[co->yieldbase+i];
        *nres=n; rc=0;
    }
    g_yp=yp.prev; V.errjmp=ej.prev;
    V.cur=prev; if(prev) prev->status=CO_RUNNING;
    return rc;
}

/* 13. task scheduler */

void sched_add(LucState *co,double wake){
    if(V.nsched==V.schedcap){
        V.schedcap=V.schedcap?V.schedcap*2:8;
        V.sched=(SchedEntry*)lrealloc(V.sched,sizeof(SchedEntry)*(size_t)V.schedcap);
    }
    V.sched[V.nsched].co=co; V.sched[V.nsched].wake=wake; V.nsched++;
    co->scheduled=1;
}
void sched_remove(int i){
    V.sched[i].co->scheduled=0;
    V.sched[i]=V.sched[--V.nsched];
}
void sched_run(void){
    Value res[32]; int nres;
    while(V.nsched>0){
        int best=0;
        for(int i=1;i<V.nsched;i++) if(V.sched[i].wake<V.sched[best].wake) best=i;
        LucState *co=V.sched[best].co;
        double wake=V.sched[best].wake;
        sched_remove(best);
        if(co->status==CO_DEAD) continue;
        double now=luc_now();
        if(wake>now) luc_sleep(wake-now);
        double elapsed=luc_now()-(wake-co->waketime);
        Value arg=mknum(elapsed>0?elapsed:0);
        if(co_resume(co,&arg,1,res,&nres)){
            Str *s=tostr(V.errval);
            luc_report_error(s->s,"this happened inside a task (task.spawn / task.delay); the rest of the program kept running");
        }
    }
}
/* Run due tasks only, no sleep; lets top-level wait pump tasks */
void sched_poll(void){
    Value res[32]; int nres;
    double now=luc_now();
    for(int i=0;i<V.nsched;){
        if(V.sched[i].wake>now){ i++; continue; }
        LucState *co=V.sched[i].co;
        double wake=V.sched[i].wake;
        sched_remove(i);
        if(co->status==CO_DEAD) continue;
        double elapsed=now-(wake-co->waketime);
        Value arg=mknum(elapsed>0?elapsed:0);
        if(co_resume(co,&arg,1,res,&nres)){
            Str *s=tostr(V.errval);
            luc_report_error(s->s,"this happened inside a task (task.spawn / task.delay); the rest of the program kept running");
        }
        now=luc_now();
    }
}


const char *const HEXD="0123456789abcdef";

int hexval(int c){
    if(c>='0'&&c<='9') return c-'0';
    if(c>='a'&&c<='f') return c-'a'+10;
    if(c>='A'&&c<='F') return c-'A'+10;
    return -1;
}

/* Arg check helpers */

double checknum(LucState *L,int base,int nargs,int i,const char *fn){
    Value v=AR(i);
    if(v.t==LT_NUM) return v.u.n;
    if(v.t==LT_STR){ double d; if(str2num(AS_STR(v)->s,AS_STR(v)->len,&d)) return d; }
    luc_error("bad argument #%d to '%s' (number expected, got %s)",i+1,fn,type_name(v));
    return 0;
}
int checkint(LucState *L,int base,int nargs,int i,const char *fn){
    double d=checknum(L,base,nargs,i,fn);
    if(!isfinite(d) || d!=floor(d) || d < (double)INT_MIN || d > (double)INT_MAX)
        luc_error("%s: integer expected", fn);
    return (int)d;
}
Str *checkstr(LucState *L,int base,int nargs,int i,const char *fn){
    Value v=AR(i);
    if(v.t==LT_STR) return AS_STR(v);
    if(v.t==LT_NUM) return tostr(v);
    luc_error("bad argument #%d to '%s' (string expected, got %s)",i+1,fn,type_name(v));
    return NULL;
}
Table *checktab(LucState *L,int base,int nargs,int i,const char *fn){
    Value v=AR(i);
    if(v.t==LT_TABLE||v.t==LT_LIST) return AS_TAB(v);
    luc_error("bad argument #%d to '%s' (table expected, got %s)",i+1,fn,type_name(v));
    return NULL;
}
Buffer *checkbuf(LucState *L,int base,int nargs,int i,const char *fn){
    Value v=AR(i);
    if(v.t==LT_BUFFER) return AS_BUF(v);
    luc_error("bad argument #%d to '%s' (buffer expected, got %s)",i+1,fn,type_name(v));
    return NULL;
}
uint32_t checku32(LucState *L,int base,int nargs,int i,const char *fn){
    double d=checknum(L,base,nargs,i,fn);
    if(!isfinite(d) || d < 0.0 || d > 4294967295.0)
        luc_error("%s: value out of uint32 range", fn);
    return (uint32_t)d;
}
/* module system */

static char g_scriptdir[1024] = "";
static char g_exepath[1024]   = "";
static int pkg_exe_dir(char *out,size_t cap);

static void luc_user_lib_dir(char *out,size_t cap){
#if defined(_WIN32)
    const char *base=getenv("APPDATA");
    if(base&&*base) snprintf(out,cap,"%s\\LUC\\luc_modules",base);
    else out[0]=0;
#else
    const char *base=getenv("HOME");
    if(base&&*base) snprintf(out,cap,"%s/.local/share/luc/luc_modules",base);
    else out[0]=0;
#endif
}

static void set_scriptdir(const char *path){
    size_t n=strlen(path);
    while(n>0 && path[n-1]!='/' && path[n-1]!='\\') n--;
    if(n>=sizeof g_scriptdir) n=sizeof g_scriptdir-1;
    memcpy(g_scriptdir,path,n); g_scriptdir[n]=0;
}

static void modname_to_path(const char *name,char *out,size_t cap){
    size_t i=0;
    for(;name[i] && i+1<cap;i++) out[i]=(name[i]=='.')?'/':name[i];
    out[i]=0;
}

static char *read_file(const char *path,int *outlen);

static char *try_dir(const char *dir,const char *rel,int *len,char *found,size_t fcap){
    char p[1024]; char *src;
    char sep=(dir[0] && dir[strlen(dir)-1]!='/' && dir[strlen(dir)-1]!='\\')? '/' : 0;
    if(sep) snprintf(p,sizeof p,"%s/%s.luc",dir,rel);
    else    snprintf(p,sizeof p,"%s%s.luc",dir,rel);
    if((src=read_file(p,len))){ snprintf(found,fcap,"%s",p); return src; }
    if(sep) snprintf(p,sizeof p,"%s/%s/init.luc",dir,rel);
    else    snprintf(p,sizeof p,"%s%s/init.luc",dir,rel);
    if((src=read_file(p,len))){ snprintf(found,fcap,"%s",p); return src; }
    return NULL;
}

char *find_module(const char *name,int *len,char *found,size_t fcap){
    char rel[512]; modname_to_path(name,rel,sizeof rel);
    char *src;
    if(*g_scriptdir && (src=try_dir(g_scriptdir,rel,len,found,fcap))) return src;
/* Fallback: try CWD if scriptdir empty */
    if((src=try_dir(".",rel,len,found,fcap))) return src;
/* Local bundle first: ./luc_modules shadows LUC_PATH */
    if((src=try_dir("luc_modules",rel,len,found,fcap))) return src;
    const char *lp=getenv("LUC_PATH");
    if(lp){
#if defined(_WIN32)
        const char sepc=';';
#else
        const char sepc=':';
#endif
        char dir[512]; const char *p=lp;
        while(*p){
            const char *q=strchr(p,sepc); if(!q) q=p+strlen(p);
            size_t n=(size_t)(q-p); if(n>=sizeof dir) n=sizeof dir-1;
            memcpy(dir,p,n); dir[n]=0;
            if(n && (src=try_dir(dir,rel,len,found,fcap))) return src;
            p = *q? q+1 : q;
        }
    }
    {
        char userlib[1024];
        luc_user_lib_dir(userlib,sizeof userlib);
        if(userlib[0]&&(src=try_dir(userlib,rel,len,found,fcap))) return src;
    }
    return NULL;
}

/* System libs only from bundle/LUC_PATH; script/cwd can't shadow them */char *find_system_module(const char *name,int *len,char *found,size_t fcap){
    char rel[512]; modname_to_path(name,rel,sizeof rel);
    char *src;
    if((src=try_dir("luc_modules",rel,len,found,fcap))) return src;
    const char *lp=getenv("LUC_PATH");
    if(lp){
#if defined(_WIN32)
        const char sepc=';';
#else
        const char sepc=':';
#endif
        char dir[512]; const char *p=lp;
        while(*p){
            const char *q=strchr(p,sepc); if(!q) q=p+strlen(p);
            size_t n=(size_t)(q-p); if(n>=sizeof dir) n=sizeof dir-1;
            memcpy(dir,p,n); dir[n]=0;
            if(n && (src=try_dir(dir,rel,len,found,fcap))) return src;
            p = *q? q+1 : q;
        }
    }
    {
        char userlib[1024];
        luc_user_lib_dir(userlib,sizeof userlib);
        if(userlib[0]&&(src=try_dir(userlib,rel,len,found,fcap))) return src;
    }
    return NULL;
}

/* Libs live by main script; packs land next to it */
const char *luc_scriptdir(void){ return g_scriptdir; }

/* First real line: 1 with `make <name>` if lib part */
int part_make_name(const char *path,char *out,size_t cap){
    FILE *f=fopen(path,"rb");
    if(!f) return 0;
    char line[512]; int ok=0;
    while(fgets(line,sizeof line,f)){
        char *p=line;
        while(*p==' '||*p=='\t'||*p=='\r'||*p=='\n') p++;
        if(!*p || (*p=='-' && p[1]=='-')) continue;
        if(*p=='!') continue;   /* !strict / !karatsuba may precede make */
        /* `import libs` precedes make: skip while scanning */
        if(!strncmp(p,"import",6) && (p[6]==' '||p[6]=='\t')){
            char *q=p+6; while(*q==' '||*q=='\t') q++;
            if(!strncmp(q,"libs",4) && (q[4]==' '||q[4]=='\t'||q[4]=='\r'||q[4]=='\n'||q[4]=='('||q[4]==0||q[4]==';'))
                continue;
        }
        if(!strncmp(p,"make",4) && (p[4]==' '||p[4]=='\t')){
            p+=4; while(*p==' '||*p=='\t') p++;
            size_t n=0;
            while(p[n] && (isalnum((unsigned char)p[n])||p[n]=='_')) n++;
            if(n && n<cap){ memcpy(out,p,n); out[n]=0; ok=1; }
        }
        break;  /* only the first meaningful line counts */
    }
    fclose(f);
    return ok;
}

static int luc_make_dirs(const char *path){
    char tmp[1024]; size_t i,n=strlen(path);
    if(!n||n>=sizeof tmp) return 0;
    memcpy(tmp,path,n+1);
    for(i=1;i<=n;i++){
        if(tmp[i]=='/'||tmp[i]=='\\'||tmp[i]==0){
            char saved=tmp[i]; tmp[i]=0;
            if(tmp[0]){
#if defined(_WIN32)
                if(!(i==2&&tmp[1]==':')&&
                   !CreateDirectoryA(tmp,NULL)&&GetLastError()!=ERROR_ALREADY_EXISTS) return 0;
#else
                if(mkdir(tmp,0777)!=0&&errno!=EEXIST) return 0;
#endif
            }
            tmp[i]=saved;
        }
    }
    return 1;
}

static int luc_copy_file(const char *src,const char *dst){
    FILE *in=fopen(src,"rb"),*out;
    char buf[16384]; size_t n; int ok=1;
    if(!in) return 0;
    out=fopen(dst,"wb");
    if(!out){ fclose(in); return 0; }
    while((n=fread(buf,1,sizeof buf,in))>0)
        if(fwrite(buf,1,n,out)!=n){ ok=0; break; }
    if(ferror(in)) ok=0;
    if(fclose(in)!=0) ok=0;
    if(fclose(out)!=0) ok=0;
    return ok;
}

static int luc_install_library(const char *path,const char *name,const char *extension){
    char dir[1024],dst[1400];
    luc_user_lib_dir(dir,sizeof dir);
    if(!dir[0]){
        fprintf(stderr,"luc: cannot determine the user library folder\n");
        return 0;
    }
    if(!luc_make_dirs(dir)){
        fprintf(stderr,"luc: cannot create the user library folder '%s'\n",dir);
        return 0;
    }
#if defined(_WIN32)
    snprintf(dst,sizeof dst,"%s\\%s%s",dir,name,extension);
#else
    snprintf(dst,sizeof dst,"%s/%s%s",dir,name,extension);
#endif
    if(!luc_copy_file(path,dst)){
        fprintf(stderr,"luc: cannot install library '%s' to '%s'\n",path,dst);
        return 0;
    }
    printf("installed library '%s' -> %s\n",name,dst);
    return 1;
}

static int luc_has_suffix(const char *name,const char *suffix){
    size_t n=strlen(name),m=strlen(suffix),i;
    if(n<m) return 0;
    for(i=0;i<m;i++)
        if(tolower((unsigned char)name[n-m+i])!=tolower((unsigned char)suffix[i])) return 0;
    return 1;
}

static int part_pack_name(const char *path,char *out,size_t cap){
    const char *base=path,*p; size_t n,i;
    if(!luc_has_suffix(path,".luic")) return 0;
    for(p=path;*p;p++) if(*p=='/'||*p=='\\') base=p+1;
    n=strlen(base)-5;
    if(!n||n>=cap) return 0;
    for(i=0;i<n;i++)
        if(!isalnum((unsigned char)base[i])&&base[i]!='_') return 0;
    memcpy(out,base,n); out[n]=0;
    return 1;
}

static int luc_file_exists(const char *path){
    FILE *f=fopen(path,"rb");
    if(!f) return 0;
    fclose(f);
    return 1;
}

static void luc_list_user_lib_dir(const char *dir,int depth,int *count){
    if(depth>16) return;
#if defined(_WIN32)
    {
        char pattern[1200]; WIN32_FIND_DATAA fd; HANDLE h;
        if(snprintf(pattern,sizeof pattern,"%s\\*",dir)>=(int)sizeof pattern) return;
        h=FindFirstFileA(pattern,&fd);
        if(h==INVALID_HANDLE_VALUE) return;
        do{
            char child[1200];
            if(!strcmp(fd.cFileName,".")||!strcmp(fd.cFileName,"..")) continue;
            if(snprintf(child,sizeof child,"%s\\%s",dir,fd.cFileName)>=(int)sizeof child) continue;
            if(fd.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY){
                if(!(fd.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)&&
                   strcmp(fd.cFileName,"node_modules")&&strcmp(fd.cFileName,".git"))
                    luc_list_user_lib_dir(child,depth+1,count);
            } else if(luc_has_suffix(fd.cFileName,".luc")||luc_has_suffix(fd.cFileName,".luic")){
                size_t n=strlen(fd.cFileName),ext=luc_has_suffix(fd.cFileName,".luic")?5:4;
                fd.cFileName[n-ext]=0;
                printf("  %s\n",fd.cFileName); (*count)++;
            }
        }while(FindNextFileA(h,&fd));
        FindClose(h);
    }
#else
    {
        DIR *d=opendir(dir); struct dirent *ent;
        if(!d) return;
        while((ent=readdir(d))!=NULL){
            char child[1200]; struct stat st;
            if(!strcmp(ent->d_name,".")||!strcmp(ent->d_name,"..")) continue;
            if(snprintf(child,sizeof child,"%s/%s",dir,ent->d_name)>=(int)sizeof child) continue;
            if(stat(child,&st)!=0) continue;
            if(S_ISDIR(st.st_mode)){
                if(strcmp(ent->d_name,"node_modules")&&strcmp(ent->d_name,".git"))
                    luc_list_user_lib_dir(child,depth+1,count);
            } else if(luc_has_suffix(ent->d_name,".luc")||luc_has_suffix(ent->d_name,".luic")){
                size_t n=strlen(ent->d_name),ext=luc_has_suffix(ent->d_name,".luic")?5:4;
                ent->d_name[n-ext]=0;
                printf("  %s\n",ent->d_name); (*count)++;
            }
        }
        closedir(d);
    }
#endif
}

static int luc_cmd_libs(void){
    static const char *core[]={"string","list","math","nums","bit32","json","buffer","io","os","task","coroutine","net",NULL};
    static const struct { const char *name,*marker; } large[]={
        {"window","SDL2.dll"},{"ai","luc_modules/ai.luc"},{"discord","luc_modules/discord.luc"},{NULL,NULL}
    };
    char exe[1024],dir[1024],user[1024]; int large_count=0,user_count=0; size_t i;
    printf("Core libraries:\n");
    for(i=0;core[i];i++) printf("  %s\n",core[i]);
    printf("Large system libraries:\n");
    if(pkg_exe_dir(exe,sizeof exe)){
#if defined(_WIN32)
        snprintf(dir,sizeof dir,"%s",exe);
#else
        snprintf(dir,sizeof dir,"%s",exe);
#endif
        for(i=0;large[i].name;i++){
            char marker[1200];
#if defined(_WIN32)
            snprintf(marker,sizeof marker,"%s\\%s",dir,large[i].marker);
#else
            snprintf(marker,sizeof marker,"%s/%s",dir,large[i].marker);
#endif
            if(luc_file_exists(marker)){ printf("  %s\n",large[i].name); large_count++; }
        }
    }
    if(!large_count) printf("  none installed\n");
    luc_user_lib_dir(user,sizeof user);
    printf("User libraries:\n");
    if(user[0]) luc_list_user_lib_dir(user,0,&user_count);
    if(!user_count) printf("  none installed\n");
    return 0;
}

static char *try_file(const char *dir,const char *filename,int *len,char *found,size_t fcap){
    char p[1024]; char *src;
    char sep=(dir[0] && dir[strlen(dir)-1]!='/' && dir[strlen(dir)-1]!='\\')? '/' : 0;
    if(sep) snprintf(p,sizeof p,"%s/%s",dir,filename);
    else    snprintf(p,sizeof p,"%s%s",dir,filename);
    if((src=read_file(p,len))){ snprintf(found,fcap,"%s",p); return src; }
    return NULL;
}

/* Find packed <name>.luic in script/cwd/bundle/PATH */
char *find_pack(const char *name,int *len,char *found,size_t fcap){
    char rel[512];
    snprintf(rel,sizeof rel,"%s.luic",name);
    char *src;
    if(*g_scriptdir && (src=try_file(g_scriptdir,rel,len,found,fcap))) return src;
    if((src=try_file(".",rel,len,found,fcap))) return src;
    if((src=try_file("luc_modules",rel,len,found,fcap))) return src;
    const char *lp=getenv("LUC_PATH");
    if(lp){
#if defined(_WIN32)
        const char sepc=';';
#else
        const char sepc=':';
#endif
        char dir[512]; const char *p=lp;
        while(*p){
            const char *q=strchr(p,sepc); if(!q) q=p+strlen(p);
            size_t n=(size_t)(q-p); if(n>=sizeof dir) n=sizeof dir-1;
            memcpy(dir,p,n); dir[n]=0;
            if(n && (src=try_file(dir,rel,len,found,fcap))) return src;
            p = *q? q+1 : q;
        }
    }
    {
        char userlib[1024];
        luc_user_lib_dir(userlib,sizeof userlib);
        if(userlib[0]&&(src=try_file(userlib,rel,len,found,fcap))) return src;
    }
    return NULL;
}

/* library registration */

void reg(Table *t,const char *name,CFn fn){
    tab_set(t,cstrv(name),mkobj(LT_CFUNC,cfunc_new(fn,name,0)));
}
Table *newlib(const char *name){
    Table *t=tab_new(0);
    tab_set(V.globals,cstrv(name),mkobj(LT_TABLE,t));
    return t;
}

/* Std libs in luc_lib_*.c, one open fn each */
static void luc_openlibs(void){
    lucL_open_base();
    lucL_open_string();
    lucL_open_list();
    lucL_open_math();
    lucL_open_os();
    lucL_open_io();
    lucL_open_buffer();
    lucL_open_coro();
    lucL_open_net();
/* Core additions on libs */
    V.listcore=tab_new(0);
    reg(V.listcore,"remove",f_core_remove);       /* By value, returns bool */
    V.tabmeta=tab_new(0);
    append_cache_init();
    reg(V.tabmeta,"keys",f_dict_keys);
    reg(V.tabmeta,"values",f_dict_values);
    tab_set(V.globals,cstrv("len"),mkobj(LT_CFUNC,cfunc_new(f_core_len,"len",0)));
    tab_set(V.globals,cstrv("pairs"), mkobj(LT_CFUNC,cfunc_new(f_lua_trap,"pairs",0)));
    tab_set(V.globals,cstrv("ipairs"),mkobj(LT_CFUNC,cfunc_new(f_lua_trap,"ipairs",0)));
}

/* init + driver */

static void luc_init(void){
    memset(&V,0,sizeof V);
    V.strcap=256;
    V.strtab=(Str**)lcalloc(sizeof(Str*)*(size_t)V.strcap);
    V.gcthresh=1u<<16;
    V.gcoff=1;                               /* No GC while bootstrapping */
    V.globals=tab_new(0);
    V.loaded=tab_new(0);                     /* Module cache */
    V.mainco=state_new(256);
    V.mainco->status=CO_RUNNING;
    V.cur=V.mainco;
    luc_openlibs();
    V.gcoff=0;
}

static int run_chunk(const char *src,int len,const char *name,int argc,char **argv,int firstarg){
    ErrJmp ej; ej.prev=V.errjmp; V.errjmp=&ej;
    if(setjmp(ej.jb)==0){
        Closure *cl=luc_compile(src,len,name);
        LucState *L=V.mainco;
        int n=(argc>firstarg)? argc-firstarg : 0;
        ensure_stack(L,n+64);
        L->top=0;
        L->stack[0]=mkobj(LT_FUNC,cl);
        for(int i=0;i<n;i++) L->stack[1+i]=cstrv(argv[firstarg+i]);
        V.cur=L;
        vm_call(L,0,n,0);
        sched_run();                      /* Drain task.delay/wait */
        fflush(stdout);
        V.errjmp=ej.prev;
        return 0;
    }
    V.errjmp=ej.prev;
    fflush(stdout);
    Str *msg=tostr(V.errval);
    luc_report_error(msg->s,NULL);
    return 1;
}

static char *read_file(const char *path,int *outlen){
    FILE *f=fopen(path,"rb");
    if(!f) return NULL;
    fseek(f,0,SEEK_END);
    long sz=ftell(f);
    fseek(f,0,SEEK_SET);
    if(sz<0){ fclose(f); return NULL; }
    char *b=(char*)lmalloc((size_t)sz+1);
    size_t n=fread(b,1,(size_t)sz,f);
    fclose(f);
    b[n]=0;
    *outlen=(int)n;
    return b;
}

/* ---- error reports (part 2: printing) ------------------------------------------------
   error[call]: attempt to call a nil value (global 'gret')
     --> game.luc:12:5
      |
   11 |     create name = "bo"
   12 |     gret(name)
      |     ^^^^ `gret` is nil here, so it cannot be called
      |
      = help: did you mean `greet`?
      = note: call stack (most recent call first): ...                                    */
static int dg_use_color(void){
    const char *nc=getenv("NO_COLOR");
    if(nc&&*nc) return 0;
#if defined(_WIN32)
    {   HANDLE h=GetStdHandle(STD_ERROR_HANDLE); DWORD m=0;
        if(h==INVALID_HANDLE_VALUE||!GetConsoleMode(h,&m)) return 0;
        if(!(m&0x0004u)&&!SetConsoleMode(h,m|0x0004u)) return 0;
        return 1; }
#else
    return isatty(2);
#endif
}
static int g_dgc;
#define DGC(x) (g_dgc?(x):"")
#define DG_RED  "\x1b[1;31m"
#define DG_BLUE "\x1b[1;34m"
#define DG_CYAN "\x1b[1;36m"
#define DG_BOLD "\x1b[1m"
#define DG_DIM  "\x1b[90m"
#define DG_RST  "\x1b[0m"

/* display column (1-based) of byte column bc on a line: tabs to 4, UTF-8 = 1 per letter */
static int dg_dcol(const char *l,int ll,int bc){
    int d=0;
    for(int i=0;i<ll&&i<bc-1;i++){
        unsigned char c=(unsigned char)l[i];
        if(c=='\t') d=(d/4+1)*4;
        else if((c&0xC0)!=0x80) d++;
    }
    return d+1;
}
static void dg_putline(const char *l,int ll){
    int d=0;
    for(int i=0;i<ll;i++){
        unsigned char c=(unsigned char)l[i];
        if(c=='\t'){ int n=(d/4+1)*4-d; while(n--){ fputc(' ',stderr); d++; } continue; }
        if((c&0xC0)!=0x80){ if(d>=220){ fputs("\xe2\x80\xa6",stderr); break; } d++; }
        fputc(c,stderr);
    }
}
/* where to underline `word` on the line (byte col, 0 = not found) */
static int dg_findword(const char *l,int ll,const char *w,int callish){
    int wl=(int)strlen(w), first=0;
    if(!wl) return 0;
    for(int i=0;i+wl<=ll;i++){
        if(memcmp(l+i,w,(size_t)wl)) continue;
        if(i>0&&(isalnum((unsigned char)l[i-1])||l[i-1]=='_')) continue;
        if(i+wl<ll&&(isalnum((unsigned char)l[i+wl])||l[i+wl]=='_')) continue;
        if(!first) first=i+1;
        if(callish){
            int j=i+wl; while(j<ll&&l[j]==' ') j++;
            if(j<ll&&(l[j]=='('||l[j]=='"'||l[j]=='{'||l[j]=='\''||l[j]=='[')) return i+1;
        } else return i+1;
    }
    return first;
}
static void dg_gutter(int w){ fprintf(stderr,"%s%*s |%s",DGC(DG_BLUE),w,"",DGC(DG_RST)); }
static void dg_srcline(int w,int n,const char *l,int ll){
    fprintf(stderr,"%s%*d |%s ",DGC(DG_BLUE),w,n,DGC(DG_RST));
    dg_putline(l,ll); fputc('\n',stderr);
}
/* the ^^^^ row: dcol/dwidth in display columns */
static void dg_mark(int w,int dcol,int dw,int primary,const char *label){
    dg_gutter(w); fputc(' ',stderr);
    for(int i=1;i<dcol;i++) fputc(' ',stderr);
    fputs(primary?DGC(DG_RED):DGC(DG_BLUE),stderr);
    for(int i=0;i<(dw<1?1:dw);i++) fputc(primary?'^':'-',stderr);
    if(label&&*label) fprintf(stderr," %s",label);
    fprintf(stderr,"%s\n",DGC(DG_RST));
}
/* span -> display col + width on its line (whole trimmed line when col is 0) */
static void dg_spanpos(const DgSpan *sp,const char *l,int ll,int *dcol,int *dw,const char *find,int fmode){
    int bc=sp->col, blen=sp->len;
    if(!bc&&find&&*find){ int f=dg_findword(l,ll,find,fmode); if(f){ bc=f; blen=(int)strlen(find); } }
    if(!bc){
        int a=0,b=ll; while(a<ll&&(l[a]==' '||l[a]=='\t')) a++;
        while(b>a&&(l[b-1]==' '||l[b-1]=='\t')) b--;
        /* leave a trailing -- comment out of the underline */
        for(int i=a;i+1<b;i++){ if(l[i]=='"'||l[i]=='\''){ char q=l[i]; i++; while(i<b&&l[i]!=q){ if(l[i]=='\\') i++; i++; } continue; }
            if(l[i]=='-'&&l[i+1]=='-'){ b=i; while(b>a&&(l[b-1]==' '||l[b-1]=='\t')) b--; break; } }
        if(b<=a){ *dcol=dg_dcol(l,ll,ll+1); *dw=1; return; }
        bc=a+1; blen=b-a;
    }
    if(bc>ll+1) bc=ll+1;
    if(blen<1) blen=1;
    if(bc-1+blen>ll) blen=ll-(bc-1)>0?ll-(bc-1):1;
    *dcol=dg_dcol(l,ll,bc);
    *dw=dg_dcol(l,ll,bc+blen)-*dcol; if(*dw<1) *dw=1;
}
static const char *dg_shortpath(const char *p){
    static char cwd[1024];
    size_t n;
#if defined(_WIN32)
    if(!GetCurrentDirectoryA(sizeof cwd,cwd)) return p;
#else
    if(!getcwd(cwd,sizeof cwd)) return p;
#endif
    n=strlen(cwd);
    if(n&&!strncmp(p,cwd,n)&&(p[n]=='/'||p[n]=='\\')) return p+n+1;
    return p;
}

void luc_report_error(const char *msg,const char *context){
    DgSpan main; char head[700], kind[24]="error";
    int have=g_dg.on&&!strcmp(g_dg.msg,msg);
    const char *src=NULL; int slen=0; char *filebuf=NULL;
    g_dgc=dg_use_color();
    fflush(stdout);
    memset(&main,0,sizeof main);
    if(have){
        main=g_dg.main;
        snprintf(head,sizeof head,"%s",g_dg.head[0]?g_dg.head:msg);
        snprintf(kind,sizeof kind,"%s",g_dg.kind);
    } else {
        /* plain "file:line: text": find ":<digits>: " */
        const char *p=msg, *cut=NULL; int line=0;
        for(;(p=strchr(p,':'))!=NULL;p++){
            const char *q=p+1; int n=0;
            while(isdigit((unsigned char)*q)){ n=n*10+(*q-'0'); q++; }
            if(q>p+1&&q[0]==':'&&q[1]==' '){ cut=q+2; line=n; break; }
        }
        if(cut){ dg_set(&main,"",line,0,0,""); snprintf(main.src,sizeof main.src,"%.*s",(int)(p-msg),msg);
                 snprintf(head,sizeof head,"%s",cut); }
        else snprintf(head,sizeof head,"%s",msg);
    }
    /* header: first line only, the rest of a long message is shown as notes below */
    char *rest=strchr(head,'\n');
    if(rest){ *rest++=0; }
    if(!strcmp(kind,"error")||!strcmp(kind,"raised"))
        fprintf(stderr,"%serror%s%s: %s%s\n",DGC(DG_RED),DGC(DG_RST),DGC(DG_BOLD),head,DGC(DG_RST));
    else
        fprintf(stderr,"%serror[%s]%s%s: %s%s\n",DGC(DG_RED),kind,DGC(DG_RST),DGC(DG_BOLD),head,DGC(DG_RST));
    if(main.line>0&&main.src[0]){
        int ll=0, w, dcol=0, dw=0, l2=0;
        const char *l=NULL;
        src=dg_source(main.src,&slen);
        if(!src){ int n=0; filebuf=read_file(main.src,&n); if(filebuf){ src=filebuf; slen=n; } }
        if(src) l=dg_line(src,slen,main.line,&ll);
        if(l) dg_spanpos(&main,l,ll,&dcol,&dw,have?g_dg.find:NULL,have?g_dg.findmode:0);
        { int mx=main.line; if(have&&g_dg.has2&&g_dg.second.line>mx) mx=g_dg.second.line;
          w=1; while(mx>=10){ w++; mx/=10; } if(w<2) w=2; }
        fprintf(stderr,"%s%*s--> %s",DGC(DG_BLUE),w-1,"",DGC(DG_RST));
        fprintf(stderr,"%s:%d",dg_shortpath(main.src),main.line);
        if(l) fprintf(stderr,":%d",dcol);
        fputc('\n',stderr);
        if(l){
            dg_gutter(w); fputc('\n',stderr);
            l2=have&&g_dg.has2&&!strcmp(g_dg.second.src,main.src)&&g_dg.second.line>0&&g_dg.second.line!=main.line;
            if(l2&&g_dg.second.line<main.line){
                int ll2=0, d2=0, w2=0; const char *s2=dg_line(src,slen,g_dg.second.line,&ll2);
                if(s2){
                    dg_srcline(w,g_dg.second.line,s2,ll2);
                    dg_spanpos(&g_dg.second,s2,ll2,&d2,&w2,NULL,0);
                    dg_mark(w,d2,w2,0,g_dg.second.label);
                    if(main.line-g_dg.second.line>4) fprintf(stderr,"%s...%s\n",DGC(DG_BLUE),DGC(DG_RST));
                    else for(int k=g_dg.second.line+1;k<main.line;k++){ int lk=0; const char *s3=dg_line(src,slen,k,&lk); if(s3) dg_srcline(w,k,s3,lk); }
                }
            } else if(main.line>1){
                /* one line of context above, when it has code */
                int lp=0; const char *pl=dg_line(src,slen,main.line-1,&lp); int blank=1;
                for(int k=0;pl&&k<lp;k++) if(pl[k]!=' '&&pl[k]!='\t'){ blank=0; break; }
                if(pl&&!blank) dg_srcline(w,main.line-1,pl,lp);
            }
            dg_srcline(w,main.line,l,ll);
            dg_mark(w,dcol,dw,1,main.label);
            if(l2&&g_dg.second.line>main.line){
                int ll2=0, d2=0, w2=0; const char *s2=dg_line(src,slen,g_dg.second.line,&ll2);
                if(s2){ if(g_dg.second.line-main.line>1) fprintf(stderr,"%s...%s\n",DGC(DG_BLUE),DGC(DG_RST));
                        dg_srcline(w,g_dg.second.line,s2,ll2); dg_spanpos(&g_dg.second,s2,ll2,&d2,&w2,NULL,0);
                        dg_mark(w,d2,w2,0,g_dg.second.label); }
            }
            dg_gutter(w); fputc('\n',stderr);
        }
        while(rest&&*rest){
            char *nl=strchr(rest,'\n'); if(nl) *nl=0;
            while(*rest==' ') rest++;
            if(*rest) fprintf(stderr,"%*s %s=%s %snote:%s %s\n",w,"",DGC(DG_BLUE),DGC(DG_RST),DGC(DG_BOLD),DGC(DG_RST),rest);
            rest=nl?nl+1:NULL;
        }
        if(have){
            for(int i=0;i<g_dg.nhelp;i++)
                fprintf(stderr,"%*s %s=%s %shelp:%s %s\n",w,"",DGC(DG_BLUE),DGC(DG_RST),DGC(DG_CYAN),DGC(DG_RST),g_dg.help[i]);
            for(int i=0;i<g_dg.nnote;i++)
                fprintf(stderr,"%*s %s=%s %snote:%s %s\n",w,"",DGC(DG_BLUE),DGC(DG_RST),DGC(DG_BOLD),DGC(DG_RST),g_dg.note[i]);
            if(g_dg.nfr>1||(g_dg.nfr==1&&(g_dg.fr[0].line!=main.line||strcmp(g_dg.fr[0].src,main.src)))){
                fprintf(stderr,"%*s %s=%s %snote:%s call stack, most recent call first:\n",w,"",DGC(DG_BLUE),DGC(DG_RST),DGC(DG_BOLD),DGC(DG_RST));
                for(int i=0;i<g_dg.nfr;i++){
                    char loc[400]; snprintf(loc,sizeof loc,"%s:%d",dg_shortpath(g_dg.fr[i].src),g_dg.fr[i].line);
                    fprintf(stderr,"%*s     %s%2d%s  %-28s %s%s%s",w,"",DGC(DG_DIM),i+1,DGC(DG_RST),loc,
                            DGC(DG_DIM),g_dg.fr[i].fn,DGC(DG_RST));
                    if(g_dg.fr[i].rep) fprintf(stderr,"  %s(x%d more, same line)%s",DGC(DG_RED),g_dg.fr[i].rep,DGC(DG_RST));
                    fputc('\n',stderr);
                }
                if(g_dg.frmore) fprintf(stderr,"%*s     %s... %d more%s\n",w,"",DGC(DG_DIM),g_dg.frmore,DGC(DG_RST));
            }
        }
        if(context&&*context) fprintf(stderr,"%*s %s=%s %snote:%s %s\n",w,"",DGC(DG_BLUE),DGC(DG_RST),DGC(DG_BOLD),DGC(DG_RST),context);
    } else {
        while(rest&&*rest){ char *nl=strchr(rest,'\n'); if(nl) *nl=0; if(*rest) fprintf(stderr,"  %s=%s %snote:%s %s\n",DGC(DG_BLUE),DGC(DG_RST),DGC(DG_BOLD),DGC(DG_RST),rest); rest=nl?nl+1:NULL; }
        if(have) for(int i=0;i<g_dg.nhelp;i++) fprintf(stderr,"  %s=%s %shelp:%s %s\n",DGC(DG_BLUE),DGC(DG_RST),DGC(DG_CYAN),DGC(DG_RST),g_dg.help[i]);
        if(context&&*context) fprintf(stderr,"  %s=%s %snote:%s %s\n",DGC(DG_BLUE),DGC(DG_RST),DGC(DG_BOLD),DGC(DG_RST),context);
    }
    free(filebuf);
    fflush(stderr);
}

/* Package installer */

/* Packages come from the repo at the release tag of this luc, so libraries always match
   the installed version: LUC 0.2.0-beta-2 -> tag v0.2.0.2, 0.2.0 -> v0.2.0.0, 0.2.5 ->
   v0.2.5.0, 1.0.0 -> v1.0.0.0. A file that tag does not have comes from main instead.
   LUC_INSTALL_URL overrides all of it. */
#ifndef LUC_REPO_RAW
#define LUC_REPO_RAW "https://raw.githubusercontent.com/hsusulist/luc/"
#endif
#define LUC_REPO_URL LUC_REPO_RAW "main"

typedef struct { const char *name; const char *desc; } PkgInfo;
static const PkgInfo PKGS[]={
    {"window","SDL2 window support (2D graphics, PNG/JPG sprites, TTF text, WAV/OGG/MP3 sound)"},
    {"ai",    "lanternl AI library - import ai (tensor, nn, tokenizer)"},
    {"discord","Discord bot library - import discord (needs a bot token)"},
};

/* "LUC 0.2.0-beta-2" -> "v0.2.0.2": major.minor.patch, then the number after the '-' (beta) */
static void pkg_version_tag(char *out,size_t cap){
    const char *v=LUC_VERSION;
    long part[4]={0,0,0,0};
    int k=0;
    if(!strncmp(v,"LUC ",4)) v+=4;
    while(k<3){
        if(!isdigit((unsigned char)*v)) break;
        part[k++]=strtol(v,(char**)&v,10);
        if(*v=='.') v++; else break;
    }
    if(*v=='-'){                                   /* -beta-2, -beta2, -beta.2, -rc-1 */
        const char *d=v;
        while(*d&&!isdigit((unsigned char)*d)) d++;
        if(*d) part[3]=strtol(d,NULL,10);
    }
    snprintf(out,cap,"v%ld.%ld.%ld.%ld",part[0],part[1],part[2],part[3]);
}
static int g_pkg_main;                            /* 1 = the tag had nothing, use main */
static const char *pkg_base_url(void){
    static char tagurl[160];
    const char *e=getenv("LUC_INSTALL_URL");
    if(e && *e) return e;
    if(g_pkg_main) return LUC_REPO_URL;
    if(!tagurl[0]){
        char tag[48]; pkg_version_tag(tag,sizeof tag);
        snprintf(tagurl,sizeof tagurl,"%s%s",LUC_REPO_RAW,tag);
    }
    return tagurl;
}

static void pkg_join_url(char *out,size_t cap,const char *rel){
    const char *b=pkg_base_url();
    size_t bl=strlen(b);
    if(bl && b[bl-1]=='/') snprintf(out,cap,"%s%s",b,rel);
    else                  snprintf(out,cap,"%s/%s",b,rel);
}

static int pkg_file_exists(const char *p){
    FILE *f=fopen(p,"rb");
    if(f) fclose(f);
    return f!=NULL;
}

static int pkg_mkdir(const char *path){
#if defined(_WIN32)
    if(CreateDirectoryA(path,NULL)) return 0;
    return GetLastError()==ERROR_ALREADY_EXISTS? 0 : -1;
#else
    return mkdir(path,0777);      /* EEXIST is fine too */
#endif
}

/* Install root: folder with luc binary */
static int pkg_exe_dir(char *out,size_t cap){
#if defined(_WIN32)
    DWORD n=GetModuleFileNameA(NULL,out,(DWORD)cap);
    if(n==0||n>=cap) return 0;
#else
    ssize_t n=readlink("/proc/self/exe",out,cap-1);
    if(n<=0){
        if(!*g_exepath) return 0;
        snprintf(out,cap,"%s",g_exepath);
    } else out[n]=0;
#endif
    char *p=strrchr(out,'/');
    char *q=strrchr(out,'\\');
    if(q && q>p) p=q;
    if(!p){ snprintf(out,cap,"."); return 1; }
    *p=0;
    return 1;
}

static void pkg_fmt_size(long bytes,char *out,size_t cap){
    if(bytes>=1024*1024) snprintf(out,cap,"%.1f MB",(double)bytes/(1024.0*1024.0));
    else if(bytes>=1024) snprintf(out,cap,"%.1f KB",(double)bytes/1024.0);
    else snprintf(out,cap,"%ld B",bytes);
}

/* Download state for messages: g_pkg_neterr = could not reach the server at all (offline,
   DNS, proxy), otherwise g_pkg_status = HTTP status when it was not 200.
   g_pkg_label != NULL draws a one-line progress bar while downloading. */
static int g_pkg_neterr, g_pkg_status;
static const char *g_pkg_label;
static int luc_stdout_console(void);

/* Download bar, LCode style: one buffered write per update (no flicker),
   accent-colored cells, redrawn at most ~12 times a second. */
static void pkg_progress(long got,long total,int done){
    static long last_ms=-1000;
    char hs[32], gs[32], line[512];
    int n=0;
    if(!g_pkg_label || !luc_stdout_console()) return;
    long now=(long)(luc_now()*1000.0);   /* wall clock: CPU time stands still while waiting on the network */
    if(!done && got>0 && total>0 && got<total && now-last_ms<80 && now>=last_ms) return;
    last_ms=now;
    pkg_fmt_size(got,gs,sizeof gs);
    pkg_fmt_size(total>0? total : got,hs,sizeof hs);
    n+=snprintf(line+n,sizeof line-(size_t)n,"\x1b[?2026h\r  \x1b[97m%-9s\x1b[0m ",g_pkg_label);
    if(total>0){
        int pct=(int)((double)got*100.0/(double)total), cells=24, fill;
        if(pct>100) pct=100;
        fill=pct*cells/100;
        n+=snprintf(line+n,sizeof line-(size_t)n,"\x1b[38;2;0;120;215m");
        for(int i=0;i<fill && n<(int)sizeof line-8;i++) n+=snprintf(line+n,sizeof line-(size_t)n,"\xe2\x96\x88");
        n+=snprintf(line+n,sizeof line-(size_t)n,"\x1b[38;2;70;70;70m");
        for(int i=fill;i<cells && n<(int)sizeof line-8;i++) n+=snprintf(line+n,sizeof line-(size_t)n,"\xe2\x96\x91");
        n+=snprintf(line+n,sizeof line-(size_t)n,"\x1b[0m %3d%%  \x1b[90m%s / %s\x1b[0m",pct,gs,hs);
    } else {
        n+=snprintf(line+n,sizeof line-(size_t)n,"\x1b[90m%s\x1b[0m",gs);
    }
    if(n>(int)sizeof line-16) n=(int)sizeof line-16;
    n+=snprintf(line+n,sizeof line-(size_t)n,"\x1b[K%s\x1b[?2026l", done? "\r\x1b[K" : "");
    fwrite(line,1,(size_t)n,stdout);
    fflush(stdout);
}

#if defined(_WIN32)

/* GET url via WinHTTP, follows redirects */
static int pkg_http_get(const char *url,const char *outpath,long *outsize){
    const char *p=url;
    int secure=1;
    g_pkg_neterr=0; g_pkg_status=0;
    if(!strncmp(p,"https://",8)){ secure=1; p+=8; }
    else if(!strncmp(p,"http://",7)){ secure=0; p+=7; }
    else return 0;
    char host[256]; const char *slash=strchr(p,'/');
    if(slash){
        if((size_t)(slash-p)>=sizeof host) return 0;
        memcpy(host,p,slash-p); host[slash-p]=0;
    } else { snprintf(host,sizeof host,"%s",p); slash="/"; }
    wchar_t whost[256], wpath[1024];
    if(!MultiByteToWideChar(CP_UTF8,0,host,-1,whost,256)) return 0;
    if(!MultiByteToWideChar(CP_UTF8,0,slash,-1,wpath,1024)) return 0;
    int ok=0;
    HINTERNET hs=WinHttpOpen(L"luc-install",WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                             WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0);
    if(!hs){ g_pkg_neterr=1; return 0; }
    WinHttpSetTimeouts(hs,10000,10000,10000,60000);
    HINTERNET hc=WinHttpConnect(hs,whost,secure?INTERNET_DEFAULT_HTTPS_PORT:INTERNET_DEFAULT_HTTP_PORT,0);
    if(!hc) g_pkg_neterr=1;
    if(hc){
        HINTERNET hr=WinHttpOpenRequest(hc,L"GET",wpath,NULL,WINHTTP_NO_REFERER,
                                        WINHTTP_DEFAULT_ACCEPT_TYPES,
                                        secure?WINHTTP_FLAG_SECURE:0);
        if(hr){
            DWORD pol=WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
            WinHttpSetOption(hr,WINHTTP_OPTION_REDIRECT_POLICY,&pol,sizeof pol);
            if(WinHttpSendRequest(hr,WINHTTP_NO_ADDITIONAL_HEADERS,0,
                                  WINHTTP_NO_REQUEST_DATA,0,0,0) &&
               WinHttpReceiveResponse(hr,NULL)){
                DWORD status=0, dsz=sizeof status, clen=0, csz=sizeof clen;
                WinHttpQueryHeaders(hr,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX,&status,&dsz,
                                    WINHTTP_NO_HEADER_INDEX);
                if(!WinHttpQueryHeaders(hr,WINHTTP_QUERY_CONTENT_LENGTH|WINHTTP_QUERY_FLAG_NUMBER,
                                        WINHTTP_HEADER_NAME_BY_INDEX,&clen,&csz,
                                        WINHTTP_NO_HEADER_INDEX)) clen=0;
                if(status!=200) g_pkg_status=(int)status;
                if(status==200){
                    FILE *f=fopen(outpath,"wb");
                    long got=0;
                    if(f){
                        ok=1;
                        for(;;){
                            DWORD avail=0, rd=0;
                            if(!WinHttpQueryDataAvailable(hr,&avail)){ ok=0; g_pkg_neterr=1; break; }
                            if(avail==0) break;
                            char *buf=(char*)malloc(avail);
                            if(!buf){ ok=0; break; }
                            if(!WinHttpReadData(hr,buf,avail,&rd)){ ok=0; g_pkg_neterr=1; free(buf); break; }
                            if(rd==0){ free(buf); break; }
                            if(fwrite(buf,1,rd,f)!=rd){ ok=0; free(buf); break; }
                            got+=(long)rd;
                            pkg_progress(got,(long)clen,0);
                            free(buf);
                        }
                        if(fclose(f)!=0) ok=0;
                        if(ok && clen>0 && got!=(long)clen){ ok=0; g_pkg_neterr=1; }  /* cut off */
                        if(!ok) remove(outpath);
                        else if(outsize) *outsize=got;
                        pkg_progress(got,(long)clen,1);
                    }
                }
            } else g_pkg_neterr=1;
            WinHttpCloseHandle(hr);
        }
        WinHttpCloseHandle(hc);
    }
    WinHttpCloseHandle(hs);
    return ok;
}

#else

/* POSIX: curl handles TLS and redirects. Exit code 22 = HTTP error status. */
static int pkg_http_get(const char *url,const char *outpath,long *outsize){
    char cmd[1600];
    int rc;
    g_pkg_neterr=0; g_pkg_status=0;
    if(strchr(url,'\'')||strchr(outpath,'\'')) return 0;
    snprintf(cmd,sizeof cmd,"curl -fL --connect-timeout 10 -s -o '%s' '%s'",outpath,url);
    rc=system(cmd);
    if(rc!=0){
        if(WIFEXITED(rc) && WEXITSTATUS(rc)==22) g_pkg_status=404; else g_pkg_neterr=1;
        remove(outpath); return 0;
    }
    if(outsize){
        FILE *f=fopen(outpath,"rb");
        if(f){ fseek(f,0,SEEK_END); *outsize=ftell(f); fclose(f); }
    }
    return 1;
}

#endif

static int pkg_has_pe_magic(const char *path){
    FILE *f=fopen(path,"rb");
    if(!f) return 0;
    int ok=fgetc(f)=='M' && fgetc(f)=='Z';
    fclose(f);
    return ok;
}

static void pkg_install_path(char *out,size_t cap,const char *sub){
    char dir[1024];
    if(!pkg_exe_dir(dir,sizeof dir)) snprintf(dir,sizeof dir,".");
    snprintf(out,cap,"%s/%s",dir,sub);
}

/* Swap tmp into place; running exe renamed to .old first on Windows */
static int pkg_put_file(const char *tmp,const char *dest){
#if defined(_WIN32)
    if(!MoveFileExA(tmp,dest,MOVEFILE_REPLACE_EXISTING)) return 0;
    return 1;
#else
    return rename(tmp,dest)==0;
#endif
}

/* "why did the download fail" for messages */
static void pkg_report_fail(const char *what){
    if(g_pkg_neterr)
        fprintf(stderr,"luc install: no internet connection - could not download %s\n"
                       "  packages are always downloaded from %s\n"
                       "  check your connection (or proxy) and try again\n",what,pkg_base_url());
    else if(g_pkg_status)
        fprintf(stderr,"luc install: the server answered HTTP %d for %s\n",g_pkg_status,what);
    else
        fprintf(stderr,"luc install: could not download %s\n",what);
}

/* GET <base>/<rel> into <tmp>, with a progress bar labelled <label>. 1 = ok */
static int pkg_fetch(const char *rel,const char *tmp,const char *label,long *size){
    char url[1200];
    long sz=0;
    int ok;
    pkg_join_url(url,sizeof url,rel);
    g_pkg_label=label;
    ok=pkg_http_get(url,tmp,&sz);
    if(!ok && g_pkg_status==404 && !g_pkg_main && !(getenv("LUC_INSTALL_URL")&&*getenv("LUC_INSTALL_URL"))){
        /* no release tag for this version yet (or the file is newer than it): take main */
        char tag[48]; pkg_version_tag(tag,sizeof tag);
        fprintf(stderr,"\r\x1b[K  \x1b[93m!\x1b[0m GitHub has no %s at tag %s - using the newest (main) instead\n",rel,tag);
        g_pkg_main=1;
        pkg_join_url(url,sizeof url,rel);
        ok=pkg_http_get(url,tmp,&sz);
        g_pkg_main=0;
    }
    g_pkg_label=NULL;
    if(size) *size=sz;
    return ok;
}

/* (a part's text may start with blank lines, so a header line ends at exactly one line break)
   Package file = a .luic container (same framing as `luc pack`):
       !luic1
       lib <name>
       parts <n>
       ==== <file name> <byte size>
       <exactly size bytes>
       ...
   Parts here are real file names (ai.luc, matrix.luc ...), so a package is not meant to be
   loaded with `import` - luc pack's own part names are plain identifiers and are rejected
   by `luc <pkg>.luic`, which keeps the two kinds from being mixed up.
   All-or-nothing: the whole file is checked first, every part is written as <name>.part,
   and only then renamed over the old files - a broken download never leaves half-updated
   modules. Returns the number of files written, or -1 (nothing changed). */
static int pkg_unpack_bundle(const char *path,const char *outdir,const char *libname){
    int len; char *src=read_file(path,&len);
    char names[128][128]; const char *bodies[128]; int sizes[128];
    int count=0, want=0, ok=1;
    const char *p, *end;
    char line[300];
    if(!src) return -1;
    p=src; end=src+len;
#define PKG_LINE() do{ size_t n_=0; while(p<end&&*p!='\n'&&*p!='\r'){ if(n_+1<sizeof line) line[n_]=*p; n_++; p++; } \
        line[n_<sizeof line?n_:sizeof line-1]=0; if(p<end&&*p=='\r') p++; if(p<end&&*p=='\n') p++; }while(0)
    PKG_LINE();
    if(strcmp(line,"!luic1")!=0) ok=0;                         /* e.g. an HTML error page */
    if(ok){ PKG_LINE(); if(strncmp(line,"lib ",4)!=0||strcmp(line+4,libname)!=0) ok=0; }
    if(ok){ PKG_LINE(); if(sscanf(line,"parts %d",&want)!=1||want<1||want>128) ok=0; }
    while(ok && count<want){
        char pn[128]; int blen=-1;
        PKG_LINE();
        if(sscanf(line,"==== %127s %d",pn,&blen)!=2||blen<0||blen>end-p){ ok=0; break; }
        for(int i=0;pn[i];i++){
            unsigned char c=(unsigned char)pn[i];
            if(!(isalnum(c)||c=='_'||c=='.'||c=='-')) ok=0;     /* no path separators, no ':' */
        }
        if(pn[0]=='.') ok=0;
        if(!ok) break;
        memcpy(names[count],pn,strlen(pn)+1);
        bodies[count]=p; sizes[count]=blen;
        p+=blen;
        if(p<end&&*p=='\r') p++;
        if(p<end&&*p=='\n') p++; else { ok=0; break; }
        count++;
    }
#undef PKG_LINE
    if(ok){
        for(int k=0;k<count&&ok;k++){
            char out[1400];
            FILE *f;
            snprintf(out,sizeof out,"%s/%s.part",outdir,names[k]);
            f=fopen(out,"wb");
            if(!f){ ok=0; break; }
            if(sizes[k]>0 && fwrite(bodies[k],1,(size_t)sizes[k],f)!=(size_t)sizes[k]) ok=0;
            if(fclose(f)!=0) ok=0;
        }
    }
    for(int k=0;k<count;k++){
        char part[1400],dest[1400];
        snprintf(part,sizeof part,"%s/%s.part",outdir,names[k]);
        snprintf(dest,sizeof dest,"%s/%s",outdir,names[k]);
        if(!ok){ remove(part); continue; }
#if defined(_WIN32)
        if(!MoveFileExA(part,dest,MOVEFILE_REPLACE_EXISTING)){ remove(part); ok=0; }
#else
        if(rename(part,dest)!=0){ remove(part); ok=0; }
#endif
    }
    free(src);
    return ok? count : -1;
}

/* ai / discord: one .luic package unpacked into luc_modules next to luc.exe */
static int pkg_install_bundle(const char *name){
    char mods[1200],tmp[1300],rel[256],label[64];
    long sz=0;
    int n;
    pkg_install_path(mods,sizeof mods,"luc_modules");
    pkg_mkdir(mods);
    snprintf(tmp,sizeof tmp,"%s/%s.luic.tmp",mods,name);
    snprintf(rel,sizeof rel,"packages/%s.luic",name);
    snprintf(label,sizeof label,"%s",name);
    if(!pkg_fetch(rel,tmp,label,&sz)){ remove(tmp); pkg_report_fail(rel); return 1; }
    n=pkg_unpack_bundle(tmp,mods,name);
    remove(tmp);
    if(n<=0){
        fprintf(stderr,"luc install: the downloaded %s package is damaged; nothing was changed\n",name);
        return 1;
    }
    { char hs[32]; pkg_fmt_size(sz,hs,sizeof hs);
      printf("  %-9s installed  %d files, %s\n",name,n,hs); }
    return 0;
}

static const char *WINDOW_EXTRA[]={
    "SDL2_ttf.dll","SDL2_image.dll","SDL2_mixer.dll",
    "libfreetype-6.dll","libharfbuzz-0.dll","libbz2-1.dll",
    "libpng16-16.dll","zlib1.dll","libbrotlidec.dll","libbrotlicommon.dll",
    "libgraphite2.dll","libglib-2.0-0.dll","libintl-8.dll","libpcre2-8-0.dll",
    "libiconv-2.dll","libjpeg-8.dll","libmpg123-0.dll","libogg-0.dll",
    "libopus-0.dll","libopusfile-0.dll","libvorbis-0.dll","libvorbisfile-3.dll",
    "libFLAC.dll","libgcc_s_seh-1.dll","libstdc++-6.dll","libwinpthread-1.dll",
    "DejaVuSans.ttf",NULL
};

/* window: SDL2 + media DLLs and the window build of luc.exe. Everything is downloaded to
   .tmp files first; nothing is replaced unless SDL2.dll and luc-win.exe both arrived. */
static int pkg_install_window(int force){
    char dll[1200],dlltmp[1250],exe[1200],exetmp[1300],oldexe[1250];
    char dir[1024],dest[1300],tmp[1400],rel[256];
    long total=0, sz=0;
    int nextra=0, nmissing=0, k;
#if !defined(_WIN32)
    if(!getenv("LUC_PKG_SELFTEST")){
        fprintf(stderr,"luc install: the window package is for Windows only\n");
        return 1;
    }
#endif
    pkg_install_path(dll,sizeof dll,"SDL2.dll");
    if(!force && pkg_file_exists(dll)){
        printf("  window    already installed (luc install -p window --force downloads it again)\n");
        return 0;
    }
    if(!pkg_exe_dir(dir,sizeof dir)) snprintf(dir,sizeof dir,".");
    snprintf(dlltmp,sizeof dlltmp,"%s.tmp",dll);
    pkg_install_path(exe,sizeof exe,"luc.exe");
    pkg_install_path(exetmp,sizeof exetmp,"luc-new.exe.tmp");
    pkg_install_path(oldexe,sizeof oldexe,"luc.exe.old");
    remove(oldexe);                                   /* stale backup from a previous swap */

    if(!pkg_fetch("dist/app/SDL2.dll",dlltmp,"SDL2.dll",&sz)||!pkg_has_pe_magic(dlltmp)){
        remove(dlltmp); pkg_report_fail("SDL2.dll"); return 1; }
    total+=sz;
    if(!pkg_fetch("dist/app/luc-win.exe",exetmp,"luc.exe",&sz)||!pkg_has_pe_magic(exetmp)){
        remove(dlltmp); remove(exetmp); pkg_report_fail("luc-win.exe"); return 1; }
    total+=sz;
    for(k=0;WINDOW_EXTRA[k];k++){                     /* extras: a missing one only disables a feature */
        snprintf(dest,sizeof dest,"%s/%s",dir,WINDOW_EXTRA[k]);
        if(!force && pkg_file_exists(dest)) continue;
        snprintf(tmp,sizeof tmp,"%s.tmp",dest);
        snprintf(rel,sizeof rel,"dist/app/%s",WINDOW_EXTRA[k]);
        sz=0;
        if(!pkg_fetch(rel,tmp,WINDOW_EXTRA[k],&sz)){
            remove(tmp);
            if(g_pkg_neterr){ /* connection dropped: undo everything */
                for(int j=0;j<k;j++){ char t2[1400]; snprintf(t2,sizeof t2,"%s/%s.tmp",dir,WINDOW_EXTRA[j]); remove(t2); }
                remove(dlltmp); remove(exetmp); pkg_report_fail(WINDOW_EXTRA[k]); return 1;
            }
            nmissing++;
            continue;
        }
        total+=sz;
    }
    /* swap in */
    if(!pkg_put_file(dlltmp,dll)){
        fprintf(stderr,"luc install: cannot replace SDL2.dll (close other LUC programs and retry)\n");
        remove(dlltmp); remove(exetmp); return 1;
    }
    {
        int moved_old=0;
        if(pkg_file_exists(exe)){
#if defined(_WIN32)
            moved_old=MoveFileExA(exe,oldexe,MOVEFILE_REPLACE_EXISTING)? 1:0;
#else
            moved_old=(rename(exe,oldexe)==0);
#endif
        }
        if(!pkg_put_file(exetmp,exe)){
            if(moved_old) pkg_put_file(oldexe,exe);    /* put the old interpreter back */
            fprintf(stderr,"luc install: cannot replace luc.exe (close other LUC programs and retry)\n");
            remove(exetmp); return 1;
        }
    }
    for(k=0;WINDOW_EXTRA[k];k++){
        snprintf(dest,sizeof dest,"%s/%s",dir,WINDOW_EXTRA[k]);
        snprintf(tmp,sizeof tmp,"%s.tmp",dest);
        if(!pkg_file_exists(tmp)) continue;
        if(!pkg_put_file(tmp,dest)){ remove(tmp); printf("  warning: cannot replace %s (file in use?)\n",WINDOW_EXTRA[k]); }
        else nextra++;
    }
    { char hs[32]; pkg_fmt_size(total,hs,sizeof hs);
      printf("  %-9s installed  luc.exe + SDL2 + %d media files, %s\n","window",nextra,hs); }
    if(nmissing) printf("  note: %d optional media file%s not on the server (some image/sound formats may be missing)\n",
                        nmissing,nmissing==1?" was":"s were");
    return 0;
}

static int pkg_is_installed(const char *name){
    char p[1300];
    if(!strcmp(name,"window")) pkg_install_path(p,sizeof p,"SDL2.dll");
    else if(!strcmp(name,"ai")) pkg_install_path(p,sizeof p,"luc_modules/ai.luc");
    else if(!strcmp(name,"discord")) pkg_install_path(p,sizeof p,"luc_modules/discord.luc");
    else return 0;
    return pkg_file_exists(p);
}

static int pkg_install_one(const char *name,int force){
    if(!strcmp(name,"window")) return pkg_install_window(force);
    if(!strcmp(name,"ai")||!strcmp(name,"discord")) return pkg_install_bundle(name);
    fprintf(stderr,"luc install: unknown package '%s' (available: window, ai, discord)\n",name);
    return 1;
}

static int luc_stdin_console(void);

/* Read one key for the package menu: 'u'/'d' arrows, '\n' enter, 27 esc, or the char */
static int pkg_menu_key(void){
#if defined(_WIN32)
    int c=_getch();
    if(c==0||c==0xE0){ c=_getch(); return c==72?'u' : c==80?'d' : 0; }
    if(c=='\r') return '\n';
    return c;
#else
    unsigned char c;
    if(read(STDIN_FILENO,&c,1)!=1) return 27;
    if(c==27){
        unsigned char s2[2];
        struct termios t; tcgetattr(STDIN_FILENO,&t);
        /* lone Esc vs. an arrow sequence: peek with a short timeout */
        struct termios t2=t; t2.c_cc[VMIN]=0; t2.c_cc[VTIME]=1; tcsetattr(STDIN_FILENO,TCSANOW,&t2);
        int n=(int)read(STDIN_FILENO,s2,2);
        tcsetattr(STDIN_FILENO,TCSANOW,&t);
        if(n==2 && s2[0]=='[') return s2[1]=='A'?'u' : s2[1]=='B'?'d' : 0;
        return 27;
    }
    if(c=='\r') return '\n';
    return c;
#endif
}

/* "luc install -p" with no name: pick a package, Enter installs it right away.
   Drawn like LCode: the whole panel is built in memory and written once per
   key press (synchronized update, rows overwritten in place, never cleared). */
typedef struct { char *b; size_t n, cap; } PkgBuf;
static void pkgb_put(PkgBuf *f,const char *fmt,...){
    va_list ap; char tmp[1024]; int k;
    va_start(ap,fmt); k=vsnprintf(tmp,sizeof tmp,fmt,ap); va_end(ap);
    if(k<0) return;
    if((size_t)k>=sizeof tmp) k=(int)sizeof tmp-1;
    if(f->n+(size_t)k+1>f->cap){
        size_t nc=f->cap? f->cap*2 : 4096;
        while(nc<f->n+(size_t)k+1) nc*=2;
        char *nb=(char*)realloc(f->b,nc); if(!nb) return;
        f->b=nb; f->cap=nc;
    }
    memcpy(f->b+f->n,tmp,(size_t)k); f->n+=(size_t)k; f->b[f->n]=0;
}
static int pkg_term_width(void){
#if defined(_WIN32)
    CONSOLE_SCREEN_BUFFER_INFO bi;
    if(GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE),&bi))
        return bi.srWindow.Right-bi.srWindow.Left+1;
#else
    struct winsize ws;
    if(ioctl(STDOUT_FILENO,TIOCGWINSZ,&ws)==0 && ws.ws_col>0) return ws.ws_col;
#endif
    return 80;
}
/* rows: title, blank, one per package, blank, hints */
static int pkg_menu_draw(int sel,int first){
    int n=(int)(sizeof PKGS/sizeof PKGS[0]), rows=n+4, W=pkg_term_width(), i;
    int namew=9, statw=11, descw;
    PkgBuf f={0};
    if(W>100) W=100;
    if(W<40) W=40;
    descw=W-4-namew-statw-2;
    if(descw<10) descw=10;
    pkgb_put(&f,"\x1b[?25l\x1b[?2026h");
    if(!first) pkgb_put(&f,"\x1b[%dA",rows);
    pkgb_put(&f,"\r\x1b[48;2;0;120;215m\x1b[97m\x1b[1m LUC \x1b[0m \x1b[97mpackages\x1b[0m"
                "  \x1b[90mfrom %s\x1b[0m\x1b[K\n",pkg_base_url());
    pkgb_put(&f,"\x1b[K\n");
    for(i=0;i<n;i++){
        int on=pkg_is_installed(PKGS[i].name);
        const char *d=PKGS[i].desc;
        int dl=(int)strlen(d);
        char desc[256];
        if(dl>descw){ snprintf(desc,sizeof desc,"%.*s\xe2\x80\xa6",descw-1,d); }
        else snprintf(desc,sizeof desc,"%-*s",descw,d);
        if(i==sel)
            pkgb_put(&f,"\r \x1b[48;2;0;120;215m\x1b[97m \xe2\x96\xb8 %-*s %s %-*s\x1b[0m\x1b[K\n",
                     namew,PKGS[i].name,desc,statw,on?"installed":"");
        else
            pkgb_put(&f,"\r    \x1b[97m%-*s\x1b[0m \x1b[90m%s\x1b[0m \x1b[92m%-*s\x1b[0m\x1b[K\n",
                     namew,PKGS[i].name,desc,statw,on?"installed":"");
    }
    pkgb_put(&f,"\x1b[K\n");
    pkgb_put(&f,"\r  \x1b[48;2;36;36;36m\x1b[38;2;120;200;255m \xe2\x86\x91\xe2\x86\x93 \x1b[0m\x1b[90m move   "
                "\x1b[48;2;36;36;36m\x1b[38;2;120;200;255m Enter \x1b[0m\x1b[90m install   "
                "\x1b[48;2;36;36;36m\x1b[38;2;120;200;255m 1-%d \x1b[0m\x1b[90m pick   "
                "\x1b[48;2;36;36;36m\x1b[38;2;120;200;255m Esc \x1b[0m\x1b[90m cancel\x1b[0m\x1b[K\n",n);
    pkgb_put(&f,"\x1b[?2026l");
    if(f.b){ fwrite(f.b,1,f.n,stdout); free(f.b); }
    fflush(stdout);
    return rows;
}
static int pkg_menu(void){
    int n=(int)(sizeof PKGS/sizeof PKGS[0]), sel=0, key, i, rc;
    if(!luc_stdin_console() || !luc_stdout_console()){
        printf("LUC packages (downloaded from %s):\n",pkg_base_url());
        for(i=0;i<n;i++)
            printf("  %-8s %-52s %s\n",PKGS[i].name,PKGS[i].desc,pkg_is_installed(PKGS[i].name)?"installed":"");
        printf("install with: luc install -p <name>    (-f / --force downloads again)\n");
        return 0;
    }
    for(i=0;i<n;i++) if(!pkg_is_installed(PKGS[i].name)){ sel=i; break; }
#if !defined(_WIN32)
    struct termios old,raw;
    tcgetattr(STDIN_FILENO,&old); raw=old;
    raw.c_lflag&=~(ICANON|ECHO); raw.c_cc[VMIN]=1; raw.c_cc[VTIME]=0;
    tcsetattr(STDIN_FILENO,TCSANOW,&raw);
#endif
    int rows=pkg_menu_draw(sel,1);
    for(;;){
        key=pkg_menu_key();
        if(key=='u'||key=='k') sel=(sel+n-1)%n;
        else if(key=='d'||key=='j') sel=(sel+1)%n;
        else if(key>='1' && key<'1'+n){ sel=key-'1'; key='\n'; }
        if(key=='\n'||key==27||key=='q') break;
        rows=pkg_menu_draw(sel,0);
    }
    /* leave the finished menu on screen, cursor back on */
    pkg_menu_draw(sel,0);
    (void)rows;
    printf("\x1b[?25h");
    fflush(stdout);
#if !defined(_WIN32)
    tcsetattr(STDIN_FILENO,TCSANOW,&old);
#endif
    if(key!='\n'){ printf("  \x1b[93mcancelled\x1b[0m\n"); return 0; }
    printf("\n");
    rc=pkg_install_one(PKGS[sel].name,pkg_is_installed(PKGS[sel].name)); /* installed: download again */
    return rc;
}

/* luc install -p [name...] [-f|--force] */
static int cmd_install(int argc,char **argv){
    int force=0, rc=0, any=0;
    for(int i=3;i<argc;i++)
        if(!strcmp(argv[i],"-f")||!strcmp(argv[i],"--force")) force=1;
        else if(argv[i][0]=='-'){
            fprintf(stderr,"luc install -p: unknown option '%s' (only -f / --force)\n",argv[i]);
            return 1;
        }
    for(int i=3;i<argc;i++){
        if(argv[i][0]=='-') continue;
        any=1;
        if(pkg_install_one(argv[i],force)!=0) rc=1;
    }
    if(!any) return pkg_menu();
    return rc;
}

static int luc_remove_user_library(const char *name){
    char dir[1024],path[1400]; int removed=0;
    luc_user_lib_dir(dir,sizeof dir);
    if(!dir[0]){ fprintf(stderr,"luc remove: cannot determine user library folder\n"); return 1; }
    for(int i=0;i<2;i++){
        const char *ext=i?".luic":".luc";
#if defined(_WIN32)
        snprintf(path,sizeof path,"%s\\%s%s",dir,name,ext);
#else
        snprintf(path,sizeof path,"%s/%s%s",dir,name,ext);
#endif
        if(remove(path)==0){ printf("removed user library '%s'\n",name); removed=1; }
        else if(errno!=ENOENT){ fprintf(stderr,"luc remove: cannot remove '%s'\n",path); return 1; }
    }
    if(!removed){ fprintf(stderr,"luc remove: user library '%s' was not found\n",name); return 1; }
    return 0;
}

static int luc_remove_system_library(const char *name){
    char dir[1024],path[1400]; int removed=0;
    static const char *ai_files[]={
        "ai.luc","bench_gpu_transformer.luc","blas.luc","data.luc","embedding.luc",
        "forge.luc","gpu.luc","gpu_transformer.luc","lmio.luc","lmlog.luc",
        "lmtrain.luc","lmtrain_gpu.luc","luaTL.luc","luatl_adapter.luc",
        "luaTL_train.luc","matrix.luc","nn.luc","optim.luc","optim2.luc",
        "positional.luc","rope.luc","tensor.luc","tensor2.luc","tokenizer.luc",
        "train.luc","transformer.luc",NULL
    };
    static const char *window_files[]={
        "SDL2.dll","SDL2_ttf.dll","SDL2_image.dll","SDL2_mixer.dll",
        "DejaVuSans.ttf","libfreetype-6.dll","libharfbuzz-0.dll","libbz2-1.dll",
        "libpng16-16.dll","zlib1.dll","libbrotlidec.dll","libbrotlicommon.dll",
        "libgraphite2.dll","libglib-2.0-0.dll","libintl-8.dll","libpcre2-8-0.dll",
        "libiconv-2.dll","libjpeg-8.dll","libmpg123-0.dll","libogg-0.dll",
        "libopus-0.dll","libopusfile-0.dll","libvorbis-0.dll","libvorbisfile-3.dll",
        "libFLAC.dll","libgcc_s_seh-1.dll","libstdc++-6.dll","libwinpthread-1.dll",NULL
    };
    if(!pkg_exe_dir(dir,sizeof dir)){ fprintf(stderr,"luc remove: cannot find LUC install folder\n"); return 1; }
    if(!strcmp(name,"ai")){
        char mods[1200];
#if defined(_WIN32)
        snprintf(mods,sizeof mods,"%s\\luc_modules",dir);
#else
        snprintf(mods,sizeof mods,"%s/luc_modules",dir);
#endif
        for(size_t i=0;ai_files[i];i++){
#if defined(_WIN32)
            snprintf(path,sizeof path,"%s\\%s",mods,ai_files[i]);
#else
            snprintf(path,sizeof path,"%s/%s",mods,ai_files[i]);
#endif
            if(remove(path)==0) removed++;
            else if(errno!=ENOENT){ fprintf(stderr,"luc remove: cannot remove '%s'\n",path); return 1; }
        }
    } else if(!strcmp(name,"discord")){
#if defined(_WIN32)
        snprintf(path,sizeof path,"%s\\luc_modules\\discord.luc",dir);
#else
        snprintf(path,sizeof path,"%s/luc_modules/discord.luc",dir);
#endif
        if(remove(path)==0) removed=1;
        else if(errno!=ENOENT){ fprintf(stderr,"luc remove: cannot remove '%s'\n",path); return 1; }
    } else if(!strcmp(name,"window")){
        for(size_t i=0;window_files[i];i++){
#if defined(_WIN32)
            snprintf(path,sizeof path,"%s\\%s",dir,window_files[i]);
#else
            snprintf(path,sizeof path,"%s/%s",dir,window_files[i]);
#endif
            if(remove(path)==0) removed++;
            else if(errno!=ENOENT){ fprintf(stderr,"luc remove: cannot remove '%s'\n",path); return 1; }
        }
    } else return -1;
    if(!removed){ fprintf(stderr,"luc remove: system library '%s' was not installed\n",name); return 1; }
    printf("removed system library '%s'\n",name);
    return 0;
}

static int cmd_remove(const char *name){
    char safe[256]; size_t n;
    if(!name||!*name){ fprintf(stderr,"usage: luc remove <library-name>\n"); return 1; }
    n=strlen(name);
    if(n>=sizeof safe){ fprintf(stderr,"luc remove: library name is too long\n"); return 1; }
    for(size_t i=0;i<n;i++){
        unsigned char c=(unsigned char)name[i];
        if(!isalnum(c)&&c!='_'&&c!='-'){
            fprintf(stderr,"luc remove: invalid library name '%s'\n",name);
            return 1;
        }
        safe[i]=(char)c;
    }
    safe[n]=0;
    if(!strcmp(safe,"base")||!strcmp(safe,"string")||!strcmp(safe,"list")||
       !strcmp(safe,"math")||!strcmp(safe,"bit32")||!strcmp(safe,"json")||
       !strcmp(safe,"os")||!strcmp(safe,"io")||
       !strcmp(safe,"buffer")||!strcmp(safe,"coroutine")||!strcmp(safe,"net")||
       !strcmp(safe,"task")){
        fprintf(stderr,"luc remove: '%s' is a built-in core library and cannot be removed\n",safe);
        return 1;
    }
    {
        int rc=luc_remove_system_library(safe);
        if(rc>=0) return rc;
    }
    return luc_remove_user_library(safe);
}

static void print_banner_tail(void){
    printf(
"\n"
"  luc <file>      run a LUC script\n"
"  luc -e \"...\"    run code from the command line\n"
"  luc install     open the installer (components, license, folder)\n"
"  luc install NAME install a large library (window, ai, discord)\n"
"  luc --libs      list core, system, and user libraries\n"
"  luc remove NAME remove an installed large or user library\n"
"  luc uninstall   uninstall LUC (use -y to confirm, -n to cancel)\n"
"  lcode uninstall remove the LCode launcher (use -y or -n)\n"
"  luc --help      full help\n");
}

/* ASCII banner synced with ascii2.txt; plain ASCII for all fonts */
static void print_ascii_banner(void){
    printf(
"██╗     ██╗   ██╗ ██████╗  Version: 0.2.0-beta-2\n"
"██║     ██║   ██║██╔════╝  License: Apache\n"
"██║     ██║   ██║██║       Repo: https://github.com/hsusulist/luc\n"
"██║     ██║   ██║██║       Welcome to luc.\n"
"██████╗╚██████╔╝╚██████╗   Type code to run it, or \"help\", \"credits\", \"license\".\n"
"╚══════╝ ╚═════╝  ╚═════╝  \n");
}

static void print_banner(void){
    printf("\n");   /* Prime line: some consoles mangle first bytes */
    /* ASCII default; braille opt-in via LUC_BRAILLE=1 */
    if(!getenv("LUC_BRAILLE")){ print_ascii_banner(); return; }
    printf(
"⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀\n"
"⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀\n"
"⠀⠀⠀⠀⠀⠀⣠⣶⣶⣿⣿⣿⣷⣶⣤⡀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀Luc 0.2.0-beta-2\n"
"⠀⠀⠀⠀⣠⣾⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣦\n"
"⠀⠀⠀⢠⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣧\n"
"⠀⠀⠀⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⡇\n"
"⠀⠀⠀⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⡇\n"
"⠀⠀⠀⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⠇\n"
"⠀⠀⠀⢻⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⣿⡟\n"
"⠀⠀⠀⠀⠈⠿⣿⣿⣿⣿⣿⣿⣿⣿⣿⠿⠋⢠⣶⣶⣶⣶⣶⣄\n"
"⠀⠀⠀⠀⠀⠀⠈⠛⠿⠿⠿⠿⠿⠿⠛⠁ ⣾⣿⣿⣿⣿⣿⣿⣿⣧\n"
"⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀   ⣿⣿⣿⣿⣿⣿⣿⣿⣿\n"
"⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀  ⠀ ⢿⣿⣿⣿⣿⣿⣿⣿⡿\n"
"⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀   ⠻⢿⣿⣿⣿⡿⠟\n"
"⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀⠀\n");
    print_banner_tail();
}

static void print_help(void){
    printf(
    "LUC %s\n\n"
    "usage: luc [command] [options] [script [args...]]\n\n"
    "run code\n"
    "  luc script.luc [args...]   run a script; arguments follow the script name\n"
    "  luc -e \"chunk\" [args...]   execute code; pass script args after the chunk\n"
    "  luc                         start the interactive shell when connected to a terminal\n"
    "  -v, --version               print version and exit\n"
    "  -h, --help                  print this help (interactive help desk in a terminal)\n"
    "  luc help [topic]            explain a topic: luc help list, luc help \"join strings\"\n"
    "  --libs                      list core, installed system, and user libraries\n\n"
    "install and editor\n"
    "  luc install                 open the installer/maintenance UI\n"
    "  luc install -c window,ai -d FOLDER -y   unattended install\n"
    "  luc install -p [pkg]        add a package from GitHub: window, ai, discord (menu if no name)\n"
    "  luc remove <name>           remove an optional system or user library\n"
    "  luc uninstall [-y|-n]       uninstall LUC; -y confirms, -n cancels\n"
    "  luc lcode [path]            open the LCode editor (also --lcode / --edit)\n"
    "  luc lcode uninstall         remove the LCode launcher\n\n"
    "variables\n"
    "  create x = 10       local variable\n"
    "  x = 10              global variable (forbidden under !strict)\n"
    "  create function f() local function\n"
    "  command m()         procedure (no return, runs for effects)\n"
    "  run m(1, 2)         run it (bare: m 1, 2; block: m: ... end)\n\n"
    "directives (first line, each on its own line)\n"
    "  !strict             ultra-strict: 'create' required, dict keys quoted,\n"
    "                      bare 'function f()' forbidden, True/False/None rejected\n"
    "  !karatsuba          exact big-int '*' for integer strings in this chunk\n\n"
    "types\n"
    "  [1, 2, 3]           list  (0-based)\n"
    "  {key: value}        dict\n"
    "  \"text\" +# num       string join ('..' is Lua and gives an error)\n"
    "  true  false  nil\n\n"
    "conditions and loops\n"
    "  if a = 1 and b = 2 then ... elseif a = 1 or b = 2 then ... end\n"
    "  if a = 1 or b = 2 then ... end\n"
    "  while a = 1 and b = 2 do ... end\n"
    "  while a = 1 or b = 2 do ... end\n"
    "  Use == for equality generally; a single = is also accepted in if/while\n"
    "  conditions. and binds tighter than or; elseif may be repeated.\n\n"
    "repeat\n"
    "  repeat 5 do                        5 times, i = 0..4\n"
    "  repeat 1, 10 as i do               i = 0..9  (stops before 10)\n"
    "  repeat 3, 10 as i do               i = 0, 3, 6, 9\n"
    "  repeat -1, 10 as i do              i = 10..0  (countdown)\n"
    "  repeat item, i in list do          iterate list\n"
    "  repeat k, v in dict do             iterate dict\n\n"
    "operators\n"
    "  == != < <= > >=     comparison\n"
    "  += -= *= /=         compound assignment\n"
    "  in  not in          membership\n"
    "  and  or  not        logic\n\n"
    "builtins\n"
    "  list.append / remove / sort\n"
    "  dict.keys() / values()\n"
    "  list[1:3]           slicing\n"
    "  tostring()  tonumber()  len()\n"
    "  string.split / trim / startswith / endswith / tohex / fromhex\n"
    "  io.replace / clearline / eraseline / clear\n"
    "  task.*   buffer.*   bit32.*\n\n"
    "modules\n"
    "  math.length(123456789) -> 9; math.length(\"hello\") -> 5\n"
    "  math.letter(2, \"hello\") -> \"e\" (letter positions start at 1)\n"
    "  math.round/floor/ceiling/abs/sqrt/sin/cos/tan/asin/acos/atan/log/clog\n"
    "  import window       system library (SDL2 graphics, build with -DLUC_WINDOW)\n"
    "  import window(\"w\")  same, bound to short name\n"
    "  import libs         user-library toolkit (unlocks make/get/pack/command)\n"
    "  require(\"name\")     third-party module from disk\n"
    "  make foo            this file is lib part foo (first line, auto-exports creates)\n"
    "  get a, b            load parts by make-name (locals)\n"
    "  pack mylib          bundle gets into mylib.luic\n"
    "  import x from lib   load part x (or symbol x) from lib.luic / lib.luc\n\n"
    "internals\n"
    "  lexer -> parser -> AST -> bytecode -> VM  (mark & sweep GC)\n"
    "  metatable-lite: __index __newindex __call __add..__pow __unm __tostring\n",
    LUC_VERSION);
}

/* GUI build: reattach parent console if no handles; double-click stays quiet */
#if defined(_WIN32)
static UINT g_saved_cp = 0;
static void luc_win_restore_cp(void){
    if(g_saved_cp) SetConsoleOutputCP(g_saved_cp);
}
/* UTF-8 console: avoid mojibake, restore codepage on exit */
static void luc_win_utf8_console(void){
    HANDLE out=GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode=0;
    if(!out || out==INVALID_HANDLE_VALUE) return;
    if(!GetConsoleMode(out,&mode)) return;   /* Redirected: bytes already UTF-8 */
    g_saved_cp=GetConsoleOutputCP();
    SetConsoleOutputCP(65001);
    atexit(luc_win_restore_cp);
}
#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004u
#endif
static void luc_win_enable_vt(HANDLE out){
    DWORD mode=0;
    if(out && out!=INVALID_HANDLE_VALUE && GetConsoleMode(out,&mode))
        SetConsoleMode(out,mode|ENABLE_VIRTUAL_TERMINAL_PROCESSING);
}
static void luc_win_attach_console(void){
    HANDLE out=GetStdHandle(STD_OUTPUT_HANDLE);
    if(out && out!=INVALID_HANDLE_VALUE){        /* Console or redirected */
        luc_win_enable_vt(out);                  /* ANSI erase works */
        return;
    }
    if(!AttachConsole(ATTACH_PARENT_PROCESS)) return;   /* Double-click: quiet */
    freopen("CONOUT$","w",stdout);
    freopen("CONOUT$","w",stderr);
    freopen("CONIN$","r",stdin);
    SetConsoleOutputCP(65001);                   /* UTF-8 output */
    SetConsoleCP(65001);
    luc_win_enable_vt(GetStdHandle(STD_OUTPUT_HANDLE));
}
#else
#define luc_win_attach_console() ((void)0)
#define luc_win_utf8_console() ((void)0)
#endif

/* full Apache-2.0 text (root LICENCE) for the `license` help topic */
static const char LUC_LICENSE[] =
"                                 Apache License\n"
"                           Version 2.0, January 2004\n"
"                        http://www.apache.org/licenses/\n"
"\n"
"   TERMS AND CONDITIONS FOR USE, REPRODUCTION, AND DISTRIBUTION\n"
"\n"
"   1. Definitions.\n"
"\n"
"      \"License\" shall mean the terms and conditions for use, reproduction,\n"
"      and distribution as defined by Sections 1 through 9 of this document.\n"
"\n"
"      \"Licensor\" shall mean the copyright owner or entity authorized by\n"
"      the copyright owner that is granting the License.\n"
"\n"
"      \"Legal Entity\" shall mean the union of the acting entity and all\n"
"      other entities that control, are controlled by, or are under common\n"
"      control with that entity. For the purposes of this definition,\n"
"      \"control\" means (i) the power, direct or indirect, to cause the\n"
"      direction or management of such entity, whether by contract or\n"
"      otherwise, or (ii) ownership of fifty percent (50%) or more of the\n"
"      outstanding shares, or (iii) beneficial ownership of such entity.\n"
"\n"
"      \"You\" (or \"Your\") shall mean an individual or Legal Entity\n"
"      exercising permissions granted by this License.\n"
"\n"
"      \"Source\" form shall mean the preferred form for making modifications,\n"
"      including but not limited to software source code, documentation\n"
"      source, and configuration files.\n"
"\n"
"      \"Object\" form shall mean any form resulting from mechanical\n"
"      transformation or translation of a Source form, including but\n"
"      not limited to compiled object code, generated documentation,\n"
"      and conversions to other media types.\n"
"\n"
"      \"Work\" shall mean the work of authorship, whether in Source or\n"
"      Object form, made available under the License, as indicated by a\n"
"      copyright notice that is included in or attached to the work\n"
"      (an example is provided in the Appendix below).\n"
"\n"
"      \"Derivative Works\" shall mean any work, whether in Source or Object\n"
"      form, that is based on (or derived from) the Work and for which the\n"
"      editorial revisions, annotations, elaborations, or other modifications\n"
"      represent, as a whole, an original work of authorship. For the purposes\n"
"      of this License, Derivative Works shall not include works that remain\n"
"      separable from, or merely link (or bind by name) to the interfaces of,\n"
"      the Work and Derivative Works thereof.\n"
"\n"
"      \"Contribution\" shall mean any work of authorship, including\n"
"      the original version of the Work and any modifications or additions\n"
"      to that Work or Derivative Works thereof, that is intentionally\n"
"      submitted to Licensor for inclusion in the Work by the copyright owner\n"
"      or by an individual or Legal Entity authorized to submit on behalf of\n"
"      the copyright owner. For the purposes of this definition, \"submitted\"\n"
"      means any form of electronic, verbal, or written communication sent\n"
"      to the Licensor or its representatives, including but not limited to\n"
"      communication on electronic mailing lists, source code control systems,\n"
"      and issue tracking systems that are managed by, or on behalf of, the\n"
"      Licensor for the purpose of discussing and improving the Work, but\n"
"      excluding communication that is conspicuously marked or otherwise\n"
"      designated in writing by the copyright owner as \"Not a Contribution.\"\n"
"\n"
"      \"Contributor\" shall mean Licensor and any individual or Legal Entity\n"
"      on behalf of whom a Contribution has been received by Licensor and\n"
"      subsequently incorporated within the Work.\n"
"\n"
"   2. Grant of Copyright License. Subject to the terms and conditions of\n"
"      this License, each Contributor hereby grants to You a perpetual,\n"
"      worldwide, non-exclusive, no-charge, royalty-free, irrevocable\n"
"      copyright license to reproduce, prepare Derivative Works of,\n"
"      publicly display, publicly perform, sublicense, and distribute the\n"
"      Work and such Derivative Works in Source or Object form.\n"
"\n"
"   3. Grant of Patent License. Subject to the terms and conditions of\n"
"      this License, each Contributor hereby grants to You a perpetual,\n"
"      worldwide, non-exclusive, no-charge, royalty-free, irrevocable\n"
"      (except as stated in this section) patent license to make, have made,\n"
"      use, offer to sell, sell, import, and otherwise transfer the Work,\n"
"      where such license applies only to those patent claims licensable\n"
"      by such Contributor that are necessarily infringed by their\n"
"      Contribution(s) alone or by combination of their Contribution(s)\n"
"      with the Work to which such Contribution(s) was submitted. If You\n"
"      institute patent litigation against any entity (including a\n"
"      cross-claim or counterclaim in a lawsuit) alleging that the Work\n"
"      or a Contribution incorporated within the Work constitutes direct\n"
"      or contributory patent infringement, then any patent licenses\n"
"      granted to You under this License for that Work shall terminate\n"
"      as of the date such litigation is filed.\n"
"\n"
"   4. Redistribution. You may reproduce and distribute copies of the\n"
"      Work or Derivative Works thereof in any medium, with or without\n"
"      modifications, and in Source or Object form, provided that You\n"
"      meet the following conditions:\n"
"\n"
"      (a) You must give any other recipients of the Work or\n"
"          Derivative Works a copy of this License; and\n"
"\n"
"      (b) You must cause any modified files to carry prominent notices\n"
"          stating that You changed the files; and\n"
"\n"
"      (c) You must retain, in the Source form of any Derivative Works\n"
"          that You distribute, all copyright, patent, trademark, and\n"
"          attribution notices from the Source form of the Work,\n"
"          excluding those notices that do not pertain to any part of\n"
"          the Derivative Works; and\n"
"\n"
"      (d) If the Work includes a \"NOTICE\" text file as part of its\n"
"          distribution, then any Derivative Works that You distribute must\n"
"          include a readable copy of the attribution notices contained\n"
"          within such NOTICE file, excluding those notices that do not\n"
"          pertain to any part of the Derivative Works, in at least one\n"
"          of the following places: within a NOTICE text file distributed\n"
"          as part of the Derivative Works; within the Source form or\n"
"          documentation, if provided along with the Derivative Works; or,\n"
"          within a display generated by the Derivative Works, if and\n"
"          wherever such third-party notices normally appear. The contents\n"
"          of the NOTICE file are for informational purposes only and\n"
"          do not modify the License. You may add Your own attribution\n"
"          notices within Derivative Works that You distribute, alongside\n"
"          or as an addendum to the NOTICE text from the Work, provided\n"
"          that such additional attribution notices cannot be construed\n"
"          as modifying the License.\n"
"\n"
"      You may add Your own copyright statement to Your modifications and\n"
"      may provide additional or different license terms and conditions\n"
"      for use, reproduction, or distribution of Your modifications, or\n"
"      for any such Derivative Works as a whole, provided Your use,\n"
"      reproduction, and distribution of the Work otherwise complies with\n"
"      the conditions stated in this License.\n"
"\n"
"   5. Submission of Contributions. Unless You explicitly state otherwise,\n"
"      any Contribution intentionally submitted for inclusion in the Work\n"
"      by You to the Licensor shall be under the terms and conditions of\n"
"      this License, without any additional terms or conditions.\n"
"      Notwithstanding the above, nothing herein shall supersede or modify\n"
"      the terms of any separate license agreement you may have executed\n"
"      with Licensor regarding such Contributions.\n"
"\n"
"   6. Trademarks. This License does not grant permission to use the trade\n"
"      names, trademarks, service marks, or product names of the Licensor,\n"
"      except as required for reasonable and customary use in describing the\n"
"      origin of the Work and reproducing the content of the NOTICE file.\n"
"\n"
"   7. Disclaimer of Warranty. Unless required by applicable law or\n"
"      agreed to in writing, Licensor provides the Work (and each\n"
"      Contributor provides its Contributions) on an \"AS IS\" BASIS,\n"
"      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or\n"
"      implied, including, without limitation, any warranties or conditions\n"
"      of TITLE, NON-INFRINGEMENT, MERCHANTABILITY, or FITNESS FOR A\n"
"      PARTICULAR PURPOSE. You are solely responsible for determining the\n"
"      appropriateness of using or redistributing the Work and assume any\n"
"      risks associated with Your exercise of permissions under this License.\n"
"\n"
"   8. Limitation of Liability. In no event and under no legal theory,\n"
"      whether in tort (including negligence), contract, or otherwise,\n"
"      unless required by applicable law (such as deliberate and grossly\n"
"      negligent acts) or agreed to in writing, shall any Contributor be\n"
"      liable to You for damages, including any direct, indirect, special,\n"
"      incidental, or consequential damages of any character arising as a\n"
"      result of this License or out of the use or inability to use the\n"
"      Work (including but not limited to damages for loss of goodwill,\n"
"      work stoppage, computer failure or malfunction, or any and all\n"
"      other commercial damages or losses), even if such Contributor\n"
"      has been advised of the possibility of such damages.\n"
"\n"
"   9. Accepting Warranty or Additional Liability. While redistributing\n"
"      the Work or Derivative Works thereof, You may choose to offer,\n"
"      and charge a fee for, acceptance of support, warranty, indemnity,\n"
"      or other liability obligations and/or rights consistent with this\n"
"      License. However, in accepting such obligations, You may act only\n"
"      on Your own behalf and on Your sole responsibility, not on behalf\n"
"      of any other Contributor, and only if You agree to indemnify,\n"
"      defend, and hold each Contributor harmless for any liability\n"
"      incurred by, or claims asserted against, such Contributor by reason\n"
"      of your accepting any such warranty or additional liability.\n"
"\n"
"   END OF TERMS AND CONDITIONS\n"
"\n"
"   APPENDIX: How to apply the Apache License to your work.\n"
"\n"
"      To apply the Apache License to your work, attach the following\n"
"      boilerplate notice, with the fields enclosed by brackets \"[]\"\n"
"      replaced with your own identifying information. (Don't include\n"
"      the brackets!)  The text should be enclosed in the appropriate\n"
"      comment syntax for the file format. We also recommend that a\n"
"      file or class name and description of purpose be included on the\n"
"      same \"printed page\" as the copyright notice for easier\n"
"      identification within third-party archives.\n"
"\n"
"   Copyright [2026] [Huỳnh Đỗ Minh Duy]\n"
"\n"
"   Licensed under the Apache License, Version 2.0 (the \"License\");\n"
"   you may not use this file except in compliance with the License.\n"
"   You may obtain a copy of the License at\n"
"\n"
"       http://www.apache.org/licenses/LICENSE-2.0\n"
"\n"
"   Unless required by applicable law or agreed to in writing, software\n"
"   distributed under the License is distributed on an \"AS IS\" BASIS,\n"
"   WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.\n"
"   See the License for the specific language governing permissions and\n"
"   limitations under the License.\n"
;
/* Interactive help shell */
#if defined(_WIN32)
static int luc_stdin_console(void){
    HANDLE h=GetStdHandle(STD_INPUT_HANDLE);
    DWORD m=0;
    return h && h!=INVALID_HANDLE_VALUE && GetConsoleMode(h,&m);
}
/* stdout is a console that understands ANSI escapes (enabled here if needed) */
static int luc_stdout_console(void){
    HANDLE h=GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD m=0;
    if(!h || h==INVALID_HANDLE_VALUE || !GetConsoleMode(h,&m)) return 0;
    if(!(m&ENABLE_VIRTUAL_TERMINAL_PROCESSING))
        if(!SetConsoleMode(h,m|ENABLE_VIRTUAL_TERMINAL_PROCESSING)) return 0;
    return 1;
}
#else
static int luc_stdin_console(void){ return isatty(STDIN_FILENO); }
static int luc_stdout_console(void){ return isatty(STDOUT_FILENO); }
#endif
/* LUC_REPL=1 forces shell, even piped */
static int repl_wanted(void){ return luc_stdin_console() || getenv("LUC_REPL") != NULL; }

/* Prompt, read line; NULL on EOF */
static char *repl_readline(const char *prompt,char *buf,size_t cap){
    fputs(prompt,stdout); fflush(stdout);
    if(!fgets(buf,(int)cap,stdin)){ printf("\n"); return NULL; }
    size_t n=strlen(buf);
    while(n && (buf[n-1]=='\n'||buf[n-1]=='\r')) buf[--n]=0;
    return buf;
}

/* Query keyword: print(..) to print, keep !strict */
static void help_key(const char *in,char *out,size_t cap){
    size_t i=0,n=0;
    while(in[i]==' '||in[i]=='\t') i++;
    if(in[i]=='!'&&n+1<cap) out[n++]=in[i++];
    while(in[i]&&(isalnum((unsigned char)in[i])||in[i]=='_')&&n+1<cap) out[n++]=in[i++];
    out[n]=0;
}

typedef struct {
    const char *name;     /* what the user types */
    const char *alias;    /* other words that lead here (Lua words, synonyms), space separated */
    const char *cat;      /* group on the overview page */
    const char *sum;      /* one line */
    const char *body;     /* explanation */
    const char *ex;       /* runnable example (type `try`), or NULL */
    const char *see;      /* related topics, space separated */
} HelpTopic;

static const char *const HELP_CATS[]={"Start","Basics","Control","Functions","Errors","Libraries","Tools",NULL};

static const HelpTopic HELP_TOPICS[] = {
/* ------------------------------------------------------------------ Start */
{"start","begin first hello tutorial learn intro basics","Start",
 "Your first LUC program, step by step.",
 "1. Make a file hello.luc with:   print(\"Hello, world!\")\n"
 "2. Run it:                         luc hello.luc\n"
 "3. Or type code right here in the luc prompt - it runs at once.\n"
 "Next topics to read: create, strings, list, if, repeat, function.",
 "create name = \"world\"\nprint(\"Hello, \" +# name +# \"!\")",
 "shell create strings run"},
{"shell","prompt repl interactive console","Start",
 "This prompt runs LUC code you type.",
 "Type a line of code and press Enter: it runs at once. An expression shows its value\n"
 "(1 + 2 shows 3). Blocks (if/while/repeat/function) continue on the next lines until\n"
 "their 'end'. Variables you create stay until you leave.\n"
 "Prompt commands: help [topic], lcode [path], clear, credit, license, exit.",
 NULL,
 "start help commands"},
{"run","script file execute args","Start",
 "Run a .luc file (with arguments).",
 "luc game.luc            runs game.luc\n"
 "luc game.luc a b        the script receives \"a\", \"b\" as ...\n"
 "luc -e \"print(1+2)\"     runs code from the command line\n"
 "Inside the script: create args = [...]  gives the arguments as a list.",
 "create function show(...)\n    print(\"got\", select(\"#\", ...), \"values\")\nend\nshow(\"a\", \"b\")",
 "commands start"},
{"commands","cli command-line terminal install uninstall version","Start",
 "Every command of the luc program.",
 "luc <file.luc> [args]        run a script\n"
 "luc -e \"<code>\"              run a snippet\n"
 "luc help [topic]             this help without the prompt\n"
 "luc --version                show the version\n"
 "luc --libs                   list installed libraries\n"
 "luc install -p [name]        add a package: window, ai, discord (menu if no name)\n"
 "luc remove <name>            remove an installed library\n"
 "luc install                  open the installer (repair / modify)\n"
 "luc uninstall [-y|-n]        remove LUC\n"
 "luc build in.luc -o out.exe  make a stand-alone .exe (Windows)\n"
 "lcode [folder]               open the LCode editor",
 NULL,
 "run lcode import"},
{"lua","differences from-lua lua-to-luc port convert","Start",
 "Coming from Lua? What is different in LUC.",
 "Lua                       LUC\n"
 "local x = 1               create x = 1\n"
 "for i = 1, 10 do          repeat 1, 1, 11 do   (or repeat 10 do)\n"
 "for k, v in pairs(t) do   repeat k, v in t do\n"
 "a .. b                    a +# b\n"
 "#t                        len(t)\n"
 "~=                        !=\n"
 "{1, 2, 3}                 [1, 2, 3]   (lists start at 0)\n"
 "{x = 1}                   {\"x\": 1}\n"
 "Writing Lua syntax gives an error that tells you the LUC way.\n"
 "tools/lua2luc converts a .lua file for you.",
 NULL,
 "create repeat strings list dict len"},
/* ------------------------------------------------------------------ Basics */
{"print","output show display echo write","Basics",
 "Show values on the screen.",
 "print(a, b, ...) prints values separated by tabs and ends the line.\n"
 "io.write(\"text\") prints without a newline.\n"
 "string.format(\"%d items\", n) builds formatted text (%d whole, %.2f decimals, %s text).",
 "print(\"score:\", 42)\nio.write(\"no newline \")\nprint(string.format(\"%.2f%%\", 12.345))",
 "strings types"},
{"create","local variable var let declare assign","Basics",
 "Make a variable.",
 "create x = 10          a variable (local to the file / block)\n"
 "create a, b = 1, 2    several at once\n"
 "x = 20                change it later (no 'create' the second time)\n"
 "x += 5                also -= *= /=\n"
 "Without 'create' a new name becomes a global (not allowed under !strict).",
 "create lives = 3\nlives -= 1\nprint(\"lives left:\", lives)",
 "types function !strict"},
{"types","type nil boolean number true false","Basics",
 "The kinds of values: number, string, list, dict, bool, nil, function.",
 "42  3.14          number\n"
 "\"hi\"  'hi'        string (text)\n"
 "[1, 2, 3]         list (0-based)\n"
 "{\"a\": 1}          dict (key -> value)\n"
 "true  false       bool\n"
 "nil               nothing\n"
 "type(x) tells which: \"number\", \"string\", \"list\", \"table\" (dict), \"boolean\", \"nil\", \"function\".",
 "print(type(1), type(\"a\"), type([1]), type({\"k\": 1}), type(nil))",
 "strings list dict numbers"},
{"strings","string text join concat +# .. quote str","Basics",
 "Text, and joining text with +#.",
 "\"double\" or 'single' quotes. \\n is a new line, \\t a tab.\n"
 "Join with +#:  \"Hi \" +# name   (numbers turn into text: \"n=\" +# 5 is \"n=5\").\n"
 "Lua's '..' is an error in LUC - use +#.\n"
 "Useful: s:upper()  s:lower()  s:len()  s:sub(1, 3) (letters 1-3: text positions start at 1)\n"
 "        s:split(\",\")  s:find(\"x\")  string.gsub(s, \"a\", \"b\") replaces text\n"
 "        s:trim()  s:startswith(\"a\")  s:contains(\"b\")  s:reverse()  tostring(x)  tonumber(s)",
 "create name = \"luc\"\nprint(\"Hi \" +# name:upper() +# \"!\")\nprint((\"a,b,c\"):split(\",\"))",
 "string print types"},
{"numbers","number math arithmetic operator plus minus divide modulo power","Basics",
 "Arithmetic: + - * / % ^ and rounding.",
 "1 + 2   7 - 3   2 * 4   7 / 2 (= 3.5)   7 % 3 (= 1, remainder)   2 ^ 10 (= 1024)\n"
 "math.floor(3.7) = 3   math.ceil(3.2) = 4   math.round(2.5)   math.abs(-4)\n"
 "math.random(1, 6) a random whole number   math.sqrt(9)   math.pi\n"
 "tonumber(\"42\") turns text into a number.",
 "print(7 / 2, 7 % 3, 2 ^ 10, math.floor(7 / 2), math.random(1, 6))",
 "math compare"},
{"list","array lists append index","Basics",
 "Ordered values: [1, 2, 3]. The first item is [0].",
 "create xs = [10, 20, 30]\n"
 "xs[0] is 10 (lists start at 0).  len(xs) is 3.\n"
 "xs:append(40)  xs:pop()  xs:remove(20) (by value)  xs:contains(20)  xs:sort()\n"
 "xs:reverse()  xs:extend([5, 6])  xs:clear()\n"
 "xs[1:3] is a slice (items 1 and 2). Loop: repeat v, i in xs do ... end",
 "create xs = [3, 1, 2]\nxs:append(5)\nxs:sort()\nprint(xs, xs[0], len(xs))\nrepeat v, i in xs do print(i, v) end",
 "dict repeat len nums"},
{"dict","table map object hash key value dictionary","Basics",
 "Key -> value pairs: {\"name\": \"bo\", \"hp\": 10}.",
 "create p = {\"name\": \"bo\", \"hp\": 10}\n"
 "p.hp  or  p[\"hp\"]  reads;  p.hp = 5  writes;  p.new = 1  adds.\n"
 "p:keys()  p:values()  len(p)\n"
 "Loop: repeat key, value in p do ... end",
 "create p = {\"name\": \"bo\", \"hp\": 10}\np.hp -= 3\nrepeat k, v in p do print(k, v) end",
 "list repeat preset"},
{"len","length size count #","Basics",
 "How many: len(list), len(dict), len(\"text\").",
 "len([1, 2, 3]) is 3, len(\"hey\") is 3, len({\"a\": 1}) is 1.\n"
 "Lua's #x is an error in LUC - use len(x).",
 "print(len([1, 2, 3]), len(\"hey\"), len({\"a\": 1}))",
 "list dict strings"},
{"comments","comment note --","Basics",
 "Notes in code: -- to the end of the line.",
 "-- this is a comment\n"
 "--[=[ a comment over\n"
 "      several lines ]=]",
 "-- nothing here runs\nprint(\"comments are skipped\") -- even after code",
 "start"},
/* ------------------------------------------------------------------ Control */
{"if","else elseif condition then when","Control",
 "Run code only when something is true.",
 "if hp <= 0 then\n    print(\"game over\")\nelseif hp < 10 then\n    print(\"low\")\nelse\n    print(\"ok\")\nend\n"
 "Combine with and / or / not. In if/while a single = also compares.",
 "create hp = 7\nif hp <= 0 then print(\"game over\")\nelseif hp < 10 then print(\"low hp\")\nelse print(\"ok\") end",
 "compare while repeat"},
{"compare","== != < > <= >= and or not equal ~= boolean condition","Control",
 "Comparing values and combining conditions.",
 "==  equal     !=  not equal     <  >  <=  >=\n"
 "and  both true     or  either true     not  flips\n"
 "and binds tighter than or. Lua's ~= is an error - use !=.",
 "create a, b = 3, 5\nprint(a == 3, a != b, a < b and b < 10, not (a > b))",
 "if while"},
{"while","loop until","Control",
 "Repeat while a condition stays true.",
 "while hp > 0 do\n    hp -= 1\nend\n"
 "'break' leaves the loop early.",
 "create n = 3\nwhile n > 0 do\n    print(\"n =\", n)\n    n -= 1\nend",
 "repeat break if"},
{"repeat","for loop times range iterate each pairs ipairs","Control",
 "The counting / each-item loop (LUC's only 'for').",
 "repeat 5 do ... end              i = 0, 1, 2, 3, 4\n"
 "repeat 2, 10 do ... end          step 2, up to (not incl.) 10: 0 2 4 6 8\n"
 "repeat 1, 5, 9 do ... end        step 1 from 5 to 8\n"
 "repeat 1(\"k\"), 3 do ... end      name the counter k instead of i\n"
 "repeat v, i in list do ... end   each item (and its index)\n"
 "repeat k, v in dict do ... end   each key and value",
 "repeat 3 do print(\"lap\", i) end\nrepeat v, i in [\"a\", \"b\"] do print(i, v) end",
 "while list dict break"},
{"break","stop exit loop","Control",
 "Leave a loop early.",
 "repeat 100 do\n    if i == 3 then break end\nend",
 "repeat 10 do\n    if i == 3 then break end\n    print(i)\nend",
 "repeat while"},
/* ------------------------------------------------------------------ Functions */
{"function","func def method return call anonymous lambda create.function","Functions",
 "Reusable code that takes inputs and gives back a value.",
 "create function add(a, b)\n    return a + b\nend\nadd(2, 3) is 5.\n"
 "Several results: return x, y.   Any number of inputs: function f(...).\n"
 "Functions are values: create sq = function(x) return x * x end\n"
 "Write one in place: create.function( code ) - its inputs are in '...':\n"
 "  create hi = create.function( print(\"hi \" +# ...) )",
 "create function area(w, h)\n    return w * h\nend\nprint(area(3, 4))",
 "command connect create"},
{"command","procedure run block","Functions",
 "A procedure: it does something and never returns a value.",
 "import libs\ncommand greet(name)\n    print(\"hi \" +# name)\nend\n"
 "Call it: greet(\"bo\"), run greet(\"bo\"), bare: greet \"bo\", or block: greet: ... end.\n"
 "Needs 'import libs' first.",
 "import libs\ncommand greet(name)\n    print(\"hi \" +# name)\nend\ngreet(\"bo\")\nrun greet(\"al\")",
 "function libs"},
{"connect","before forward hoist later","Functions",
 "Use a preset or function that is written further down the file.",
 "create e = connect(preset.page1())        presets are ready before any code runs\n"
 "print(connect(function.add(2, 3)))        this line waits, then runs right after\n"
 "create function add(a, b) ... end         'create function add'\n"
 "Inside a function body the call runs when that function runs\n"
 "(clear error if the function is not created yet).",
 "print(connect(function.twice(21)))\ncreate function twice(x) return x * 2 end",
 "preset function"},
{"preset","settings config options setup","Functions",
 "A named block of key: value settings, no code inside.",
 "create preset page1()\n    title: Shop 1/2\n    color: 0x00ff00\nend\n"
 "page1() or preset.page1() gives a fresh dict; page1({\"title\": \"x\"}) changes one value.\n"
 "Text needs no quotes; numbers and true/false convert by themselves.\n"
 "page1.add(\"Sword\", 50)  page1.remove(\"Sword\")  page1.remove(1)  page1.get(k)  page1.keys()",
 "create preset hero()\n    name: Bo\n    hp: 100\nend\ncreate h = hero()\nprint(h.name, h.hp + 1)",
 "dict connect"},
{"task","async spawn wait background coroutine thread sleep delay","Functions",
 "Run things side by side and wait without freezing.",
 "task.spawn(function() ... end)   start a background task\n"
 "task.wait(seconds)                pause this task (others keep running)\n"
 "os.sleep(seconds) pauses everything.",
 "task.spawn(function()\n    task.wait(0.1)\n    print(\"second\")\nend)\nprint(\"first\")",
 "function"},
/* ------------------------------------------------------------------ Errors */
{"error","errors raise throw exception bug traceback","Errors",
 "Stop with a message: error(\"text\").",
 "error(\"bad input\") stops the program with that message (and the line).\n"
 "assert(x > 0, \"x must be positive\") stops when the condition is false.\n"
 "Catch errors with pcall.\n"
 "Reading an error report:\n"
 "  error[call]: what went wrong (kind in [ ]: syntax, call, index, type, argument)\n"
 "   --> file:line:column  then the code, with ^^^ under the exact spot\n"
 "   = help: how to fix it    = note: more facts, and the call stack (who called whom)\n"
 "Set NO_COLOR=1 for a report without colors.",
 "create ok, msg = pcall(function() error(\"boom\") end)\nprint(ok, msg)",
 "pcall !strict"},
{"pcall","try catch protect safe","Errors",
 "Run a function and catch its error instead of stopping.",
 "create ok, result = pcall(f, arg1, arg2)\n"
 "ok is true and result is f's value - or ok is false and result is the error text.",
 "create ok, err = pcall(function() return 1 + nil end)\nprint(ok, err)",
 "error"},
{"!strict","strict","Errors",
 "Put !strict on line 1 for stricter checks.",
 "Variables need 'create', dict keys need quotes, bare 'function f()' is not allowed,\n"
 "Python's True/False/None are rejected. Catches typos early.\n"
 "!karatsuba on line 1 makes * of huge integer strings exact.",
 NULL,
 "create error"},
/* ------------------------------------------------------------------ Libraries */
{"import","library module lib require use load package","Libraries",
 "Load a library.",
 "import nums                 math helpers: random, list, matrix, sets, finance...\n"
 "import window(\"w\")          graphics - binds the short name w\n"
 "import net(\"n\")  import ai  import discord(\"bot\")\n"
 "Big libraries need installing once: luc install -p window | ai | discord.\n"
 "Your own code: create m = require(\"file\") loads file.luc next to the script.",
 "import nums\nprint(random.randomInt(1, 6), search.order([3, 1, 2]))",
 "nums window ai net discord libs"},
{"nums","numpy utils helpers","Libraries",
 "import nums: random, list, search, matrix, sets, finance, string, time.",
 "After import nums these groups are globals (and also nums.matrix, nums.random...).\n"
 "Topics: random list matrix search sets finance string time math.",
 "import nums\nprint(matrix.add([[1, 2]], [[10, 20]]), sets.union([1, 2], [2, 3]))",
 "random matrix search sets finance math"},
{"math","floor ceil sqrt sin cos abs round pi stats","Libraries",
 "Built-in math (no import needed).",
 "math.floor/ceil/round/abs/sqrt/sin/cos/tan/atan2/log/exp, math.pi, math.huge\n"
 "math.random(), math.random(n), math.random(a, b)\n"
 "Stats: math.sum/mean/median/mode/variance/stdDev/percentile(list, p)\n"
 "Big numbers: math.karatsuba(\"123...\", \"456...\"), math.factorial(50), math.bigpow(2, 100)",
 "print(math.sqrt(16), math.mean([1, 2, 3, 4]), math.factorial(20))",
 "numbers nums"},
{"string","text-library split trim format","Libraries",
 "string.* text helpers (also as methods: s:upper()).",
 "string.split(s, \",\")  trim  upper  lower  sub  find  rep  reverse  format\n"
 "startswith  endswith  contains  gsub  match  gmatch  tohex  fromhex",
 "print(string.trim(\"  hi  \"), string.rep(\"ab\", 3), (\"x-y\"):split(\"-\")[1])",
 "strings"},
{"random","rand dice shuffle","Libraries",
 "Random numbers (math.random, or random.* after import nums).",
 "math.random(1, 6)   no import needed.\n"
 "After import nums: random.randomInt(a, b)  random.uniform(a, b)  random.choice(list)\n"
 "random.shuffle(list)  random.seed(n)  random.normal(mean, sd)",
 "import nums\nrandom.seed(1)\nprint(random.randomInt(1, 6), random.choice([\"a\", \"b\", \"c\"]))",
 "nums math"},
{"matrix","linear algebra matmul vector numpy","Libraries",
 "Matrices as nested lists (import nums).",
 "matrix.matMul(a, b)  transpose  det  inverse  solve  dot  norm  eigen  qr  svd\n"
 "Element-wise: matrix.add  sub  mul  div  pow  relu  sigmoid  tanh  softmax  sum  mean  apply",
 "import nums\nprint(matrix.matMul([[1, 2], [3, 4]], [[1], [1]]), matrix.det([[1, 2], [3, 4]]))",
 "nums ai"},
{"search","sort order find filter","Libraries",
 "Searching and ordering lists (import nums).",
 "search.order(list) sorts highest first   orderIndex(list) positions, lowest first\n"
 "maxIndex  minIndex  insertIndex(sorted, v)\n"
 "distinct(list)  findNonzero(list)  filter(list, function(x) return x > 0 end)",
 "import nums\nprint(search.order([3, 1, 2]), search.maxIndex([4, 9, 2]))",
 "nums list"},
{"sets","union intersect","Libraries",
 "Set math on lists (import nums).",
 "sets.union(a, b)  intersect  difference  symmetricDiff  isSubset  isSuperset  isDisjoint",
 "import nums\nprint(sets.intersect([1, 2, 3], [2, 3, 4]))",
 "nums"},
{"finance","money loan payment interest","Libraries",
 "Excel-style money math (import nums).",
 "finance.payment(rate, n, pv)  presentValue  futureValue  netPresentValue(rate, flows)\n"
 "internalRate(flows)  interestRate  periodCount  compound(p, rate, n)  discount",
 "import nums\nprint(finance.payment(0.05 / 12, 60, 10000))",
 "nums"},
{"time","date clock now timer","Libraries",
 "Clocks and dates.",
 "os.time() seconds since 1970   os.now() precise seconds   os.clock() CPU time\n"
 "os.date(\"%Y-%m-%d\")   after import nums: time.dateString(ts, fmt)  time.timeSpan(a, b)",
 "print(os.date(\"%Y-%m-%d\"), os.time() > 0)",
 "task"},
{"ai","lanternl neural network train model machine-learning rl reinforcement","Libraries",
 "import ai: lanternl - train neural networks and language models.",
 "luc install -p ai first.\n"
 "ai.LMTrain({\"data\": text, \"epochs\": 5}):run() trains a small text model.\n"
 "ai.rl.env / ai.rl.agent: an AI learns your game (demos/ai_libaries/ai_race.luc).\n"
 "GPU: \"backend\": \"gpu\" (Linux + NVIDIA), several GPUs: \"gpus\": 2.\n"
 "More: demos/ai_libaries/ and luc_modules/README.txt.",
 NULL,
 "matrix import"},
{"net","http web request download server socket tcp","Libraries",
 "import net(\"n\"): HTTP and TCP.",
 "n.get(url)  n.post(url, body, content_type, headers)  n.request(method, url, ...)\n"
 "n.serve(port) for a server. Examples: demos/net_libaries/.",
 NULL,
 "import"},
{"window","graphics game draw sdl screen sprite sound key mouse","Libraries",
 "import window(\"w\"): 2D games and drawing.",
 "luc install -p window first.\n"
 "w.start(\"Title\", 800, 600)  while w.running() do  w.clear(\"navy\")  w.circle(x, y, r, \"yellow\")\n"
 "w.rect  line  text  triangle  ellipse  image  key(\"left\")  key_pressed(\"space\")  mouse  w.update()  end\n"
 "Examples: demos/window_libaries/pong.luc, minesweeper.luc.",
 NULL,
 "import"},
{"discord","bot chat slash","Libraries",
 "import discord(\"bot\"): Discord bots.",
 "luc install -p discord first.\n"
 "bot:run(\"TOKEN\") (or bot:run() reads DISCORD_TOKEN)\n"
 "while bot.on do if bot.prefix(\"!\") == \"ping\" then bot.msg:send(\"pong\") end end\n"
 "Any message: bot.allowed(\"general\", create.function( if bot.msg.is(\"hi\") then ... end ))\n"
 "  bot.msg.is(\"hi\") = exact text, bot.msg.has(\"bro\") = has that word; add channels after the text.\n"
 "Slash commands, buttons, embeds, store: demos/discord_libaries/.",
 NULL,
 "preset import"},
{"libs","make get pack luic user-library share","Libraries",
 "Your own libraries: make / get / pack.",
 "import libs, then 'make add' as the first code line makes the file a part;\n"
 "'get add, sub' loads parts; 'pack mymath' bundles them into mymath.luic to share.\n"
 "Examples: demos/libs_libaries/.",
 NULL,
 "import command"},
/* ------------------------------------------------------------------ Tools */
{"lcode","editor ide edit code vscode","Tools",
 "LCode, the built-in editor: lcode [folder].",
 "Open:  lcode .   (or type lcode in this prompt)\n"
 "Files: Ctrl+S save, F5 save and run, F6 next error, Ctrl+F find, Ctrl+Z / Ctrl+Y undo / redo.\n"
 "Panes: Ctrl+E switch, Ctrl+B hide the file tree, Ctrl+` terminal.\n"
 "Commands in the terminal: :help  :setting  :theme  :find  :pfind  :plugin  :git  :run\n"
 "Brackets and quotes close by themselves (turn off in :setting).",
 NULL,
 "commands"},
{NULL,NULL,NULL,NULL,NULL,NULL,NULL}
};

/* ---- help desk ------------------------------------------------------------------
   help                 overview of every topic, by group
   <topic>              a topic page (summary, explanation, example, related)
   try [topic]          run the example of the last (or named) topic
   search <words>       find topics mentioning the words
   anything else        Lua words, typos and questions are matched to topics       */

static int hd_color=0;
#define HD_T(s)  (hd_color?"\x1b[1;36m" s "\x1b[0m":s)
static const char *hd_on(const char *c){ return hd_color?c:""; }
static const char *hd_off(void){ return hd_color?"\x1b[0m":""; }

static void hd_lower(const char *in,char *out,size_t cap){
    size_t n=0;
    for(;*in&&n+1<cap;in++) out[n++]=(char)tolower((unsigned char)*in);
    out[n]=0;
}
/* word w (len n) appears in the space separated list */
static int hd_inlist(const char *list,const char *w,size_t n){
    const char *p=list;
    while(p&&*p){
        while(*p==' ') p++;
        const char *e=p; while(*e&&*e!=' ') e++;
        if((size_t)(e-p)==n&&!strncmp(p,w,n)) return 1;
        p=e;
    }
    return 0;
}
static const HelpTopic *hd_exact(const char *k){
    for(const HelpTopic *t=HELP_TOPICS;t->name;t++)
        if(!strcmp(t->name,k)) return t;
    for(const HelpTopic *t=HELP_TOPICS;t->name;t++)
        if(hd_inlist(t->alias,k,strlen(k))) return t;
    return NULL;
}
static int hd_dist(const char *a,const char *b){          /* edit distance, capped */
    int la=(int)strlen(a), lb=(int)strlen(b);
    if(la>30||lb>30) return 99;
    int d[32][32];
    for(int i=0;i<=la;i++) d[i][0]=i;
    for(int j=0;j<=lb;j++) d[0][j]=j;
    for(int i=1;i<=la;i++) for(int j=1;j<=lb;j++){
        int c=d[i-1][j-1]+(a[i-1]!=b[j-1]);
        if(d[i-1][j]+1<c) c=d[i-1][j]+1;
        if(d[i][j-1]+1<c) c=d[i][j-1]+1;
        d[i][j]=c;
    }
    return d[la][lb];
}
/* case-insensitive "word w occurs in text" */
static int hd_textword(const char *text,const char *w){
    size_t n=strlen(w);
    if(n<3) return 0;
    for(const char *p=text;*p;p++){
        size_t i=0;
        while(i<n&&p[i]&&tolower((unsigned char)p[i])==w[i]) i++;
        if(i==n) return 1;
    }
    return 0;
}
static const char *HD_STOP=" a an the to in of is it do i how what can my me and or with for on make use get ";
static int hd_stop(const char *w){
    char b[48]; if(strlen(w)>30) return 0;
    snprintf(b,sizeof b," %s ",w);
    return strstr(HD_STOP,b)!=NULL;
}
/* score every topic against the words of a question */
static int hd_rank(const char *q,const HelpTopic **best,int maxn){
    char low[256]; hd_lower(q,low,sizeof low);
    int score[128]={0}; int nt=0;
    for(const HelpTopic *t=HELP_TOPICS;t->name;t++) nt++;
    const char *p=low;
    while(*p){
        while(*p&&!(isalnum((unsigned char)*p)||*p=='!'||*p=='+'||*p=='#'||*p=='.'||*p=='~'||*p=='=')) p++;
        const char *e=p;
        while(*e&&(isalnum((unsigned char)*e)||*e=='!'||*e=='+'||*e=='#'||*e=='.'||*e=='~'||*e=='='||*e=='-')) e++;
        size_t n=(size_t)(e-p);
        if(n>0&&n<40){
            char w[40]; memcpy(w,p,n); w[n]=0;
            if(!hd_stop(w)){
                int i=0;
                for(const HelpTopic *t=HELP_TOPICS;t->name;t++,i++){
                    if(!strcmp(t->name,w)) score[i]+=10;
                    else if(hd_inlist(t->alias,w,n)) score[i]+=7;
                    else if(n>=4&&hd_dist(t->name,w)<=1) score[i]+=5;
                    if(hd_textword(t->sum,w)) score[i]+=3;
                    if(hd_textword(t->body,w)) score[i]+=1;
                }
            }
        }
        p=e; if(*p) p++;
    }
    int got=0;
    for(int k=0;k<maxn;k++){
        int bi=-1,bs=0;
        for(int i=0;i<nt;i++) if(score[i]>bs){ bs=score[i]; bi=i; }
        if(bi<0) break;
        best[got++]=&HELP_TOPICS[bi]; score[bi]=0;
    }
    return got;
}
/* closest names for a single mistyped word */
static int hd_near(const char *k,const HelpTopic **best,int maxn){
    int got=0;
    for(int lim=1;lim<=2&&got<maxn;lim++)
        for(const HelpTopic *t=HELP_TOPICS;t->name&&got<maxn;t++){
            int d=hd_dist(t->name,k);
            int dup=0; for(int i=0;i<got;i++) if(best[i]==t) dup=1;
            if(!dup&&d==lim&&(int)strlen(k)>=3) best[got++]=t;
        }
    for(const HelpTopic *t=HELP_TOPICS;t->name&&got<maxn;t++){          /* prefix: "func" */
        int dup=0; for(int i=0;i<got;i++) if(best[i]==t) dup=1;
        if(!dup&&strlen(k)>=3&&!strncmp(t->name,k,strlen(k))) best[got++]=t;
    }
    return got;
}

static void hd_overview(void){
    printf("%sLUC help%s - type a topic below, a Lua word (for, local, ..), or a question.\n",
           hd_on("\x1b[1;36m"),hd_off());
    for(int c=0;HELP_CATS[c];c++){
        printf("  %s%-10s%s",hd_on("\x1b[1m"),HELP_CATS[c],hd_off());
        int col=12;
        for(const HelpTopic *t=HELP_TOPICS;t->name;t++){
            if(strcmp(t->cat,HELP_CATS[c])) continue;
            int w=(int)strlen(t->name)+2;
            if(col+w>92){ printf("\n%12s",""); col=12; }
            printf("%s  ",t->name); col+=w;
        }
        printf("\n");
    }
    printf("  %stry%s runs a topic's example   %ssearch <words>%s finds topics   %sback%s / %sexit%s leave\n",
           hd_on("\x1b[33m"),hd_off(),hd_on("\x1b[33m"),hd_off(),hd_on("\x1b[33m"),hd_off(),hd_on("\x1b[33m"),hd_off());
}

static void hd_indent(const char *text,const char *pre){
    const char *p=text;
    while(*p){
        const char *e=strchr(p,'\n'); size_t n=e?(size_t)(e-p):strlen(p);
        printf("%s%.*s\n",pre,(int)n,p);
        p+=n; if(*p) p++;
    }
}

static void hd_page(const HelpTopic *t){
    printf("\n%s%s%s - %s\n",hd_on("\x1b[1;36m"),t->name,hd_off(),t->sum);
    hd_indent(t->body,"  ");
    if(t->ex){
        printf("%s  example%s (type %stry%s to run it):\n",hd_on("\x1b[1m"),hd_off(),hd_on("\x1b[33m"),hd_off());
        printf("%s",hd_on("\x1b[32m"));
        hd_indent(t->ex,"    ");
        printf("%s",hd_off());
    }
    if(t->see&&*t->see) printf("  %ssee also:%s %s\n",hd_on("\x1b[2m"),hd_off(),t->see);
    printf("\n");
}

static void hd_list(const HelpTopic **b,int n){
    for(int i=0;i<n;i++) printf("  %s%-10s%s %s\n",hd_on("\x1b[1;36m"),b[i]->name,hd_off(),b[i]->sum);
}

static int repl_eval(const char *src,int quiet_incomplete);

/* answer one line typed in the help desk (or after `help ` in the shell);
   *last remembers the topic for `try` */
static void hd_answer(const char *line,const HelpTopic **last){
    char q[256]; size_t n=0;
    while(*line==' '||*line=='\t') line++;
    for(;line[n]&&n+1<sizeof q;n++) q[n]=line[n];
    while(n&&(q[n-1]==' '||q[n-1]=='\t'||q[n-1]=='?')) n--;
    q[n]=0;
    char low[256]; hd_lower(q,low,sizeof low);
    if(!low[0]||!strcmp(low,"help")||!strcmp(low,"topics")||!strcmp(low,"?")){ hd_overview(); return; }
    if(!strncmp(low,"try",3)&&(low[3]==0||low[3]==' ')){
        const char *arg=low+3; while(*arg==' ') arg++;
        const HelpTopic *t=*arg?hd_exact(arg):*last;
        if(!t){ printf("Open a topic first (for example: list), then type try.\n"); return; }
        if(!t->ex){ printf("'%s' has no example that runs here - read it with: %s\n",t->name,t->name); return; }
        printf("%s> running the '%s' example%s\n",hd_on("\x1b[2m"),t->name,hd_off());
        repl_eval(t->ex,0);
        *last=t;
        return;
    }
    if(!strncmp(low,"search ",7)){
        const HelpTopic *b[8]; int k=hd_rank(low+7,b,8);
        if(!k) printf("Nothing mentions '%s'. Type help for the list of topics.\n",low+7);
        else hd_list(b,k);
        return;
    }
    const HelpTopic *t=hd_exact(low);
    if(t){ hd_page(t); *last=t; return; }
    /* Lua habits get a direct answer */
    if(!strcmp(low,"..")||!strcmp(low,"~=")||!strcmp(low,"#")){
        t=hd_exact(!strcmp(low,"..")?"strings":!strcmp(low,"~=")?"compare":"len");
        hd_page(t); *last=t; return;
    }
    const HelpTopic *b[4]; int k=0;
    if(!strchr(low,' ')) k=hd_near(low,b,3);
    if(k==1&&!strchr(low,' ')){
        printf("(no topic '%s' - showing '%s')\n",q,b[0]->name);
        hd_page(b[0]); *last=b[0]; return;
    }
    if(k==0) k=hd_rank(low,b,3);
    if(k==0){ printf("No help for '%s'. Type help to see every topic.\n",q); return; }
    if(k==1||strchr(low,' ')){
        /* a question: show the best page, list the others */
        hd_page(b[0]); *last=b[0];
        if(k>1){ printf("Also related:\n"); hd_list(b+1,k-1); }
        return;
    }
    printf("Did you mean:\n"); hd_list(b,k);
}

static void repl_help_loop(void){
    char buf[512];
    const HelpTopic *last=NULL;
    hd_color=luc_stdout_console();
    hd_overview();
    for(;;){
        if(!repl_readline("|  help \xe2\x9d\xaf ",buf,sizeof buf)) return;
        char low[64]; hd_lower(buf,low,sizeof low);
        char *p=low; while(*p==' ') p++;
        size_t n=strlen(p); while(n&&(p[n-1]==' '||p[n-1]=='\t')) p[--n]=0;
        if(!strcmp(p,"exit")||!strcmp(p,"quit")||!strcmp(p,"back")||!strcmp(p,"q")) return;
        hd_answer(buf,&last);
    }
}

/* `luc help [topic words]` outside the prompt */
static int cmd_help(int argc,char **argv,int first){
    char q[256]; q[0]=0;
    for(int i=first;i<argc;i++){
        if(strlen(q)+strlen(argv[i])+2>=sizeof q) break;
        if(q[0]) strcat(q," ");
        strcat(q,argv[i]);
    }
    const HelpTopic *last=NULL;
    hd_color=luc_stdout_console();
    if(!strncmp(q,"try",3)){ printf("Use try inside the help desk (run: luc, then help).\n"); return 0; }
    hd_answer(q,&last);
    return 0;
}

/* ---- the luc prompt runs code ----------------------------------------------------
   An expression shows its value; statements run; blocks continue on the next lines.
   A top-level `create x = ...` keeps x for the next lines (it becomes a global here). */
static void repl_show(Value v,int top){
    if(v.t==LT_STR&&top){
        Str *s=AS_STR(v);
        printf("%s\"%.*s\"%s",hd_on("\x1b[32m"),(int)s->len,s->s,hd_off());
        return;
    }
    Str *s=tostr(v);
    fwrite(s->s,1,(size_t)s->len,stdout);
}
/* compile+run; 1 ok, 0 error, -1 incomplete (needs more lines; only when quiet_incomplete) */
static int repl_eval(const char *src,int quiet_incomplete){
    LucState *L=V.mainco;
    ErrJmp ej; ej.prev=V.errjmp; V.errjmp=&ej;
    volatile int savenci=L->nci, savetop=L->top, savec=g_cdepth;
    volatile int phase=0;
    static char experr[512];            /* why the "return <line>" try failed */
    experr[0]=0;
    size_t sl=strlen(src);
    char *expr=(char*)lmalloc(sl+16);
    memcpy(expr,"return ",7); memcpy(expr+7,src,sl+1);
    if(setjmp(ej.jb)==0){
        Closure *cl=NULL;
        phase=1;
        {   /* try as an expression first: 1 + 2 shows 3 */
            ErrJmp e2; e2.prev=V.errjmp; V.errjmp=&e2;
            if(setjmp(e2.jb)==0){ cl=luc_compile(expr,(int)strlen(expr),"prompt"); V.errjmp=e2.prev;
                                  luc_dg_add_source("prompt",src,(int)sl); }
            else { V.errjmp=e2.prev; cl=NULL;
                   Str *em=tostr(V.errval); snprintf(experr,sizeof experr,"%s",em->s); }
        }
        int isexpr = cl!=NULL;
        phase=2;
        if(!cl) cl=luc_compile(src,(int)sl,"prompt");
        phase=3;
        int base=L->top;
        ensure_stack(L,base+64);
        L->stack[base]=mkobj(LT_FUNC,cl);
        V.cur=L;
        int n=vm_call(L,base,0,isexpr?-1:0);
        sched_run();
        if(isexpr&&n>0){
            for(int i=0;i<n;i++){ if(i) printf("\t"); repl_show(L->stack[base+i],1); }
            printf("\n");
        }
        fflush(stdout);
        L->top=savetop;
        V.errjmp=ej.prev;
        free(expr);
        return 1;
    }
    V.errjmp=ej.prev;
    L->nci=savenci; L->top=savetop; g_cdepth=savec;
    free(expr);
    fflush(stdout);
    Str *msg=tostr(V.errval);
    /* "... near '<eof>'": the code just stops early, more lines may finish it */
    int incomplete = strstr(msg->s,"near '<eof>'")||strstr(msg->s,"unfinished long")||
                     (phase==2&&strstr(experr,"near '<eof>'"));   /* "1 +" : unfinished expression */
    if(phase==2&&quiet_incomplete&&incomplete) return -1;
    if(phase==2&&strstr(experr,"near '<eof>'")&&!strstr(msg->s,"near '<eof>'")) msg=str_fromc(experr);
    luc_report_error(msg->s,NULL);
    /* point Lua users and typos at help */
    if(strstr(msg->s,"Lua syntax")) fprintf(stderr,"%s  (type: help lua)%s\n",hd_on("\x1b[2m"),hd_off());
    return 0;
}

/* `create x = 1` at the prompt keeps x for later lines: drop the leading create */
static void repl_rewrite(char *line){
    char *p=line; while(*p==' '||*p=='\t') p++;
    if(strncmp(p,"create",6)||!(p[6]==' '||p[6]=='\t')) return;
    char *q=p+6; while(*q==' '||*q=='\t') q++;
    if(!strncmp(q,"preset",6)&&(q[6]==' '||q[6]=='\t')) return;   /* preset keeps its form */
    if(!strncmp(q,"command",7)&&(q[7]==' '||q[7]=='\t')) return;
    memmove(p,q,strlen(q)+1);                                      /* create function f -> function f */
}

#if defined(_WIN32)
#  include "lcode-window/lcode.c"
#else
#  include "lcode-linux/lcode.c"
#endif

static void lcode_cmd(const char *line);

static void interactive_shell(void){
    char buf[1024];
    char *acc=NULL; size_t an=0, acap=0;
    hd_color=luc_stdout_console();
    printf("%sType LUC code to run it, or help to learn LUC.%s\n",hd_on("\x1b[2m"),hd_off());
    for(;;){
        if(!repl_readline(acc?"|  \xe2\x80\xa6 ":"|  \xe2\x9d\xaf ",buf,sizeof buf)) { free(acc); return; }
        if(!acc){
            char low[1024]; hd_lower(buf,low,sizeof low);
            char *k=low; while(*k==' '||*k=='\t') k++;
            size_t kn=strlen(k); while(kn&&(k[kn-1]==' '||k[kn-1]=='\t')) k[--kn]=0;
            if(!kn) continue;
            if(!strcmp(k,"exit")||!strcmp(k,"quit")||!strcmp(k,"exit()")||!strcmp(k,"quit()")) return;
            if(!strcmp(k,"help")||!strcmp(k,"help()")){ repl_help_loop(); continue; }
            if(!strncmp(k,"help ",5)){ const HelpTopic *last=NULL; hd_answer(k+5,&last); continue; }
            if(!strcmp(k,"credit")||!strcmp(k,"credits")){ printf("made by hsusulist\n"); continue; }
            if(!strcmp(k,"license")||!strcmp(k,"licence")){ printf("%s",LUC_LICENSE); continue; }
            if(!strcmp(k,"clear")||!strcmp(k,"cls")){ printf("\x1b[2J\x1b[H"); fflush(stdout); continue; }
            if(!strcmp(k,"lcode")||!strcmp(k,"lccode")||!strncmp(k,"lcode ",6)||!strncmp(k,"lccode ",7)){
                char *b2=buf; while(*b2==' '||*b2=='\t') b2++;
                lcode_cmd(b2); continue;
            }
            repl_rewrite(buf);
        }
        size_t bl=strlen(buf);
        if(an+bl+2>acap){ acap=(an+bl+2)*2; acc=(char*)lrealloc(acc,acap); }
        memcpy(acc+an,buf,bl); an+=bl; acc[an++]='\n'; acc[an]=0;
        /* an empty line inside an unfinished block: run it anyway to show the error */
        int force = (bl==0);
        int r=repl_eval(acc,!force);
        if(r==-1) continue;
        free(acc); acc=NULL; an=0; acap=0;
    }
}

/* lcode [path]: open file, dir, or cwd (lccode kept as legacy alias) */
static void lcode_cmd(const char *line){
    const char *p=line;
    /* skip command word (lcode or lccode), keep [path] */
    while(*p && *p!=' ' && *p!='\t' && *p!='\r' && *p!='\n') p++;
    char path[1024];
    size_t n;
    while(*p==' '||*p=='\t') p++;
    n=strlen(p);
    while(n && (p[n-1]==' '||p[n-1]=='\t'||p[n-1]=='\r'||p[n-1]=='\n')) n--;
    if(n>=2 && ((p[0]=='"'&&p[n-1]=='"')||(p[0]=='\''&&p[n-1]=='\''))){ p++; n-=2; }
    if(n==0){ lc_code(NULL); return; }
    if(n>=sizeof path){ printf("path too long.\n"); return; }
    memcpy(path,p,n); path[n]=0;
    lc_code(path);
}

static int luc_program_is_lcode(const char *path){
    const char *base=path,*p;
    for(p=path;*p;p++) if(*p=='/'||*p=='\\') base=p+1;
    if(strlen(base)==5){
        static const char name[]="lcode"; size_t i;
        for(i=0;i<5;i++) if(tolower((unsigned char)base[i])!=name[i]) return 0;
        return 1;
    }
    if(strlen(base)==9){
        static const char name[]="lcode.exe"; size_t i;
        for(i=0;i<9;i++) if(tolower((unsigned char)base[i])!=name[i]) return 0;
        return 1;
    }
    return 0;
}

#if defined(_WIN32)
static int luc_file_is_file(const char *path){
    DWORD attr=GetFileAttributesA(path);
    return attr!=INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

static int luc_exe_directory(char *out,size_t cap){
    DWORD n=GetModuleFileNameA(NULL,out,(DWORD)cap);
    if(n==0 || n>=cap){ out[0]=0; return 0; }
    char *slash=strrchr(out,'\\');
    char *slash2=strrchr(out,'/');
    if(slash2 && (!slash || slash2>slash)) slash=slash2;
    if(slash) *slash=0; else out[0]=0;
    return 1;
}

static int luc_installer_script(char *out,size_t cap){
    char dir[1024];
    int n;
    if(!out||cap==0) return 0;
    if(luc_exe_directory(dir,sizeof dir)){
        n=snprintf(out,cap,"%s\\install.ps1",dir);
        if(n>=0&&(size_t)n<cap&&luc_file_is_file(out)) return 1;
        n=snprintf(out,cap,"%s\\core\\install.ps1",dir);
        if(n>=0&&(size_t)n<cap&&luc_file_is_file(out)) return 1;
    }
    const char *local=getenv("LOCALAPPDATA");
    if(local){
        n=snprintf(out,cap,"%s\\Programs\\LUC\\install.ps1",local);
        if(n>=0&&(size_t)n<cap&&luc_file_is_file(out)) return 1;
        n=snprintf(out,cap,"%s\\LUC\\install.ps1",local);
        if(n>=0&&(size_t)n<cap&&luc_file_is_file(out)) return 1;
    }
    out[0]=0;
    return 0;
}

static int luc_state_exists(void){
    const char *local=getenv("LOCALAPPDATA");
    if(!local) return 0;
    char path[1024];
    snprintf(path,sizeof path,"%s\\LUC\\state.json",local);
    return luc_file_is_file(path);
}

static int luc_installer_pending(void){
    if(getenv("LUC_NO_FIRST_RUN") || getenv("LUC_NO_INSTALLER")) return 0;
    if(luc_state_exists()) return 0;
    if(!repl_wanted()) return 0;
    char script[1024];
    return luc_installer_script(script,sizeof script);
}

static int append_quoted_arg(char *dst,size_t cap,const char *arg){
    size_t len=strlen(dst);
    int backslashes=0;
    if(len+2>=cap) return 0;
    dst[len++]='"';
    for(const char *p=arg; *p; p++){
        if(*p=='\\'){
            backslashes++;
            continue;
        }
        if(*p=='"'){
            for(int i=0;i<backslashes*2+1;i++){
                if(len+1>=cap) return 0;
                dst[len++]='\\';
            }
            if(len+1>=cap) return 0;
            dst[len++]='"';
        } else {
            for(int i=0;i<backslashes;i++){
                if(len+1>=cap) return 0;
                dst[len++]='\\';
            }
            if(len+1>=cap) return 0;
            dst[len++]=*p;
        }
        backslashes=0;
    }
    for(int i=0;i<backslashes*2;i++){
        if(len+1>=cap) return 0;
        dst[len++]='\\';
    }
    if(len+1>=cap) return 0;
    dst[len++]='"';
    dst[len]=0;
    return 1;
}

static int append_process_arg(char *dst,size_t cap,const char *arg){
    size_t n=strlen(dst);
    if(n+1>=cap) return 0;
    if(n) dst[n++]=' ';
    dst[n]=0;
    return append_quoted_arg(dst,cap,arg);
}

static int run_process_wait(const char *command_line){
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si,sizeof si);
    si.cb=sizeof si;
    ZeroMemory(&pi,sizeof pi);
    char *buffer=(char*)malloc(strlen(command_line)+1);
    if(!buffer) return -1;
    strcpy(buffer,command_line);
    BOOL ok=CreateProcessA(NULL,buffer,NULL,NULL,TRUE,0,NULL,NULL,&si,&pi);
    free(buffer);
    if(!ok) return -1;
    WaitForSingleObject(pi.hProcess,INFINITE);
    DWORD code=1;
    GetExitCodeProcess(pi.hProcess,&code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)code;
}

static int run_process_detached(const char *command_line){
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char *buffer=(char*)malloc(strlen(command_line)+1);
    if(!buffer) return 0;
    strcpy(buffer,command_line);
    ZeroMemory(&si,sizeof si); si.cb=sizeof si;
    ZeroMemory(&pi,sizeof pi);
    BOOL ok=CreateProcessA(NULL,buffer,NULL,NULL,FALSE,CREATE_NO_WINDOW,NULL,NULL,&si,&pi);
    free(buffer);
    if(!ok) return 0;
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return 1;
}

static int confirm_cli_action(const char *label,int argc,char **argv,int first){
    int choice=-1;
    for(int i=first;i<argc;i++){
        if(!strcmp(argv[i],"-y")||!strcmp(argv[i],"-Y")||!strcmp(argv[i],"--yes")){
            if(choice!=-1){ fprintf(stderr,"duplicate confirmation option\n"); return 0; }
            choice=1;
        } else if(!strcmp(argv[i],"-n")||!strcmp(argv[i],"--no")){
            if(choice!=-1){ fprintf(stderr,"choose only one of -y or -n\n"); return 0; }
            choice=0;
        } else {
            fprintf(stderr,"unknown option '%s' (use -y or -n)\n",argv[i]);
            return 0;
        }
    }
    if(choice>=0) return choice;
    {
        char line[32];
        printf("%s [y/N]: ",label); fflush(stdout);
        if(!fgets(line,sizeof line,stdin)) return 0;
        return line[0]=='y'||line[0]=='Y';
    }
}

static int cmd_uninstall(int argc,char **argv,int first){
    char dir[1024],pattern[1200],command[2048];
    WIN32_FIND_DATAA fd; HANDLE h; int yes;
    yes=confirm_cli_action("Uninstall LUC and remove its installed files?",argc,argv,first);
    if(!yes){ puts("Uninstall cancelled."); return 0; }
    if(!luc_exe_directory(dir,sizeof dir)){ fprintf(stderr,"luc uninstall: cannot locate install folder\n"); return 1; }
    if(snprintf(pattern,sizeof pattern,"%s\\unins*.exe",dir)>=(int)sizeof pattern){ fprintf(stderr,"luc uninstall: install path is too long\n"); return 1; }
    h=FindFirstFileA(pattern,&fd);
    if(h==INVALID_HANDLE_VALUE){ fprintf(stderr,"luc uninstall: Inno Setup uninstaller was not found in '%s'\n",dir); return 1; }
    FindClose(h);
    {
        char uninstaller[1200];
        if(snprintf(uninstaller,sizeof uninstaller,"%s\\%s",dir,fd.cFileName)>=(int)sizeof uninstaller){
            fprintf(stderr,"luc uninstall: uninstaller path is too long\n"); return 1;
        }
        command[0]=0;
        if(!append_process_arg(command,sizeof command,uninstaller)||
           !append_process_arg(command,sizeof command,"/SILENT")||
           !append_process_arg(command,sizeof command,"/SUPPRESSMSGBOXES")||
           !append_process_arg(command,sizeof command,"/NORESTART")){
            fprintf(stderr,"luc uninstall: command line is too long\n"); return 1;
        }
    }
    if(!run_process_detached(command)){
        fprintf(stderr,"luc uninstall: could not start the uninstaller\n"); return 1;
    }
    puts("LUC uninstaller started.");
    return 0;
}

static int cmd_lcode_uninstall(int argc,char **argv,int first){
    char dir[1024],launcher[1200],ps[3000],command[4096];
    int yes=confirm_cli_action("Uninstall the LCode launcher? Plugin files will be kept.",argc,argv,first);
    if(!yes){ puts("Uninstall cancelled."); return 0; }
    if(!luc_exe_directory(dir,sizeof dir)){ fprintf(stderr,"lcode uninstall: cannot locate install folder\n"); return 1; }
    if(snprintf(launcher,sizeof launcher,"%s\\lcode.exe",dir)>=(int)sizeof launcher){
        fprintf(stderr,"lcode uninstall: launcher path is too long\n"); return 1;
    }
    /* Defer deletion until this lcode.exe process exits; keep installed plugins intact. */
    {
        char ps_path[1200]; size_t n=0;
        for(const char *p=launcher;*p;p++){
            if(*p=='\''){ if(n+2>=sizeof ps_path) return 1; ps_path[n++]='\''; }
            if(n+1>=sizeof ps_path) return 1;
            ps_path[n++]=*p;
        }
        ps_path[n]=0;
        snprintf(ps,sizeof ps,
            "$waitForPid=%lu; while(Get-Process -Id $waitForPid -ErrorAction SilentlyContinue){Start-Sleep -Milliseconds 250}; "
            "Remove-Item -LiteralPath '%s' -Force -ErrorAction SilentlyContinue; "
            "$k='Registry::HKEY_CURRENT_USER\\Software\\Classes\\.cfg\\OpenWithProgids'; "
            "Remove-ItemProperty -LiteralPath $k -Name LUC.PluginConfig -ErrorAction SilentlyContinue; "
            "Remove-Item -LiteralPath 'Registry::HKEY_CURRENT_USER\\Software\\Classes\\LUC.PluginConfig' -Recurse -Force -ErrorAction SilentlyContinue",
            (unsigned long)GetCurrentProcessId(),ps_path);
    }
    command[0]=0;
    if(!append_process_arg(command,sizeof command,"powershell.exe")||
       !append_process_arg(command,sizeof command,"-NoProfile")||
       !append_process_arg(command,sizeof command,"-Command")||
       !append_process_arg(command,sizeof command,ps)){
        fprintf(stderr,"lcode uninstall: command line is too long\n"); return 1;
    }
    if(!run_process_detached(command)){ fprintf(stderr,"lcode uninstall: could not start cleanup\n"); return 1; }
    puts("LCode launcher removal scheduled. Installed plugin files were kept.");
    return 0;
}

static int install_option_value(const char *name,int argc,char **argv,int *index,const char **value){
    if(*index+1>=argc){
        fprintf(stderr,"luc install: %s needs a value\n",name);
        return 0;
    }
    *value=argv[++(*index)];
    return 1;
}

static int cmd_installer(int argc,char **argv){
    char script[1024];
    if(!luc_installer_script(script,sizeof script)){
        fprintf(stderr,
            "luc install: install.ps1 was not found next to luc.exe.\n"
            "Download it from:\n"
            "  https://raw.githubusercontent.com/hsusulist/luc/main/install.ps1\n");
        return 1;
    }
    const char *ps[64];
    int n=0;
    ps[n++]="powershell.exe";
    ps[n++]="-NoProfile";
    ps[n++]="-ExecutionPolicy";
    ps[n++]="Bypass";
    ps[n++]="-File";
    ps[n++]=script;
    for(int i=2;i<argc;i++){
        const char *a=argv[i];
        const char *value=NULL;
        if(!strcmp(a,"-c") || !strcmp(a,"--components")){
            if(!install_option_value(a,argc,argv,&i,&value)) return 1;
            ps[n++]="-Components"; ps[n++]=value;
        } else if(!strcmp(a,"-d") || !strcmp(a,"--dir") || !strcmp(a,"--install-path")){
            if(!install_option_value(a,argc,argv,&i,&value)) return 1;
            ps[n++]="-InstallPath"; ps[n++]=value;
        } else if(!strcmp(a,"--archive")){
            if(!install_option_value(a,argc,argv,&i,&value)) return 1;
            ps[n++]="-ArchivePath"; ps[n++]=value;
        } else if(!strcmp(a,"--source")){
            if(!install_option_value(a,argc,argv,&i,&value)) return 1;
            ps[n++]="-Source"; ps[n++]=value;
        } else if(!strcmp(a,"-y") || !strcmp(a,"--yes")){
            ps[n++]="-Yes";
        } else if(!strcmp(a,"--no-path")){
            ps[n++]="-NoPath";
        } else if(!strcmp(a,"--no-env")){
            ps[n++]="-NoEnvironmentChanges";
        } else if(!strcmp(a,"-f") || !strcmp(a,"--force")){
            ps[n++]="-Force";
        } else if(!strcmp(a,"--quiet")){
            ps[n++]="-Quiet";
        } else if(!strcmp(a,"--no-color")){
            ps[n++]="-NoColor";
        } else if(!strcmp(a,"--allow-unsigned")){
            ps[n++]="-AllowUnsigned";
        } else {
            fprintf(stderr,"luc install: unknown option '%s'\n",a);
            return 1;
        }
        if(n>56){
            fprintf(stderr,"luc install: too many arguments\n");
            return 1;
        }
    }
    ps[n]=NULL;
    char command[8192];
    command[0]=0;
    for(int i=0;i<n;i++){
        if(i>0) strncat(command," ",sizeof(command)-strlen(command)-1);
        if(!append_quoted_arg(command,sizeof command,ps[i])){
            fprintf(stderr,"luc install: command line is too long\n");
            return 1;
        }
    }
    int rc=run_process_wait(command);
    if(rc==-1){
        fprintf(stderr,"luc install: could not start powershell.exe\n");
        return 1;
    }
    return rc;
}
#else
static int luc_state_exists(void){ return 1; }
static int luc_installer_pending(void){ return 0; }
static int cmd_installer(int argc,char **argv){
    (void)argc; (void)argv;
    fprintf(stderr,"luc install is only available on Windows.\n");
    return 1;
}
static int cmd_uninstall(int argc,char **argv,int first){
    (void)argc; (void)argv; (void)first;
    fprintf(stderr,"luc uninstall is only available on Windows.\n");
    return 1;
}
static int cmd_lcode_uninstall(int argc,char **argv,int first){
    (void)argc; (void)argv; (void)first;
    fprintf(stderr,"lcode uninstall is only available on Windows.\n");
    return 1;
}
#endif

int    luc_argc=0;
char **luc_argv=NULL;

int main(int argc,char **argv){
    luc_argc=argc; luc_argv=argv;
    luc_win_attach_console();
    luc_win_utf8_console();
    if(argc>0) snprintf(g_exepath,sizeof g_exepath,"%s",argv[0]);
    luc_init();
    {   char *esrc=NULL; int elen=0;
        if(luc_aot_embedded(&esrc,&elen)){          /* Built executable */
            set_scriptdir(argv[0]);
            int rc=run_chunk(esrc,elen,"=(embedded)",argc,argv,1);
            free(esrc);
            return rc;
        }
    }

    if(argc>0&&luc_program_is_lcode(argv[0])){
        const char *start=NULL;
        if(argc>1&&!strcmp(argv[1],"uninstall"))
            return cmd_lcode_uninstall(argc,argv,2);
        if(argc>1) start=!strcmp(argv[1],"--lcode")?(argc>2?argv[2]:NULL):argv[1];
        lc_code(start);
        return 0;
    }

    if(argc<2){
        if(luc_installer_pending()){
            int rc=cmd_installer(argc,argv);
            if(rc!=0) return rc;
            if(!luc_state_exists()) return 0;
        }
        print_banner(); if(repl_wanted()) interactive_shell(); return 0;
    }
    

    if(strcmp(argv[1],"--version")==0||strcmp(argv[1],"-v")==0){
        printf("%s  [C99 register VM + x86-64 JIT]\n",LUC_VERSION);
        return 0;
    }
    if(strcmp(argv[1],"--help")==0||strcmp(argv[1],"-h")==0){
        if(repl_wanted()){ print_banner(); repl_help_loop(); return 0; }
        print_help();
        return 0;
    }
    if(strcmp(argv[1],"help")==0)
        return cmd_help(argc,argv,2);
    if(strcmp(argv[1],"--libs")==0)
        return luc_cmd_libs();
    if(strcmp(argv[1],"remove")==0)
        return cmd_remove(argc>2?argv[2]:NULL);
    if(strcmp(argv[1],"uninstall")==0)
        return cmd_uninstall(argc,argv,2);
    if(strcmp(argv[1],"-e")==0){
        if(argc<3){ fprintf(stderr,"luc: '-e' needs an argument\n"); return 1; }
        return run_chunk(argv[2],(int)strlen(argv[2]),"=(command line)",argc,argv,3);
    }
    if(strcmp(argv[1],"--edit")==0||strcmp(argv[1],"--lcode")==0
       ||strcmp(argv[1],"lcode")==0||strcmp(argv[1],"lccode")==0){
        if(argc>2&&!strcmp(argv[2],"uninstall"))
            return cmd_lcode_uninstall(argc,argv,3);
        lc_code(argc>2?argv[2]:NULL);
        return 0;
    }

    if(strcmp(argv[1],"build")==0){
        if(argc<3){ fprintf(stderr,"luc build: usage: luc build in.luc -o out.exe\n"); return 1; }
        const char *outp="out.exe";
        for(int i=3;i+1<argc;i++)
            if(strcmp(argv[i],"-o")==0){ outp=argv[i+1]; break; }
        int blen=0; char *bsrc=read_file(argv[2],&blen);
        if(!bsrc){ fprintf(stderr,"luc: cannot open '%s'\n",argv[2]); return 1; }
        int off=0; if(blen>1 && bsrc[0]=='#'){ while(off<blen && bsrc[off]!='\n') off++; }
        set_scriptdir(argv[2]);
        int rc=luc_aot_build(bsrc+off,blen-off,outp);
        free(bsrc);
    return rc;
    }

    if(strcmp(argv[1],"install")==0){
        /* luc install            -> installs/maintains LUC itself (install.ps1)
           luc install -p [pkg]   -> optional packages, always downloaded from GitHub */
        if(argc>2 && (!strcmp(argv[2],"-p")||!strcmp(argv[2],"--package")))
            return cmd_install(argc,argv);
        if(argc==2 || argv[2][0]=='-')
            return cmd_installer(argc,argv);
        if(!strcmp(argv[2],"window")||!strcmp(argv[2],"ai")||!strcmp(argv[2],"discord"))
            fprintf(stderr,"luc install: packages are installed with -p:  luc install -p %s\n",argv[2]);
        else
            fprintf(stderr,"luc install: unknown argument '%s'\n"
                           "  luc install            install or repair LUC itself\n"
                           "  luc install -p <pkg>   add a package (window, ai, discord)\n",argv[2]);
        return 1;
    }

    {
        char libname[256];
        if(part_make_name(argv[1],libname,sizeof libname))
            return luc_install_library(argv[1],libname,".luc")?0:1;
        if(part_pack_name(argv[1],libname,sizeof libname))
            return luc_install_library(argv[1],libname,".luic")?0:1;
    }

    int len=0;
    char *src=read_file(argv[1],&len);
    if(!src){ fprintf(stderr,"luc: cannot open '%s'\n",argv[1]); return 1; }
/* Allow leading #! line */
    int off=0;
    if(len>1 && src[0]=='#'){ while(off<len && src[off]!='\n') off++; }
    set_scriptdir(argv[1]);
    int rc=run_chunk(src+off,len-off,argv[1],argc,argv,2);
    free(src);
    return rc;
}
