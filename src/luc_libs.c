/* all standard libs in one unit */
/* cleanup 2026-09-01 */
#if defined(_WIN32) && !defined(WIN32_LEAN_AND_MEAN)
#define WIN32_LEAN_AND_MEAN      /* lean windows.h (net uses winsock2) */
#endif
#if defined(_WIN32) && !defined(_CRT_RAND_S)
#define _CRT_RAND_S
#endif
#include "luc.h"

static void luc_nums_open(Table *math,Table *random);
static void luc_nums_bind(Table *nums);


/* luc_lib_base.c */
/* base lib: print, tostring, pcall, require, xpcall */
/* base */

LFN(f_print){ UNUSED_SELF;
    for(int i=0;i<nargs;i++){
        Str *s=tostr(L->stack[base+i]);
        if(i) fputc('\t',stdout);
        fwrite(s->s,1,(size_t)s->len,stdout);
    }
    fputc('\n',stdout);
    return 0;
}
LFN(f_tostring){ UNUSED_SELF; RET(0,mkobj(LT_STR,tostr(AR(0)))); return 1; }
LFN(f_tonumber){ UNUSED_SELF;
    Value v=AR(0);
    if(nargs>=2){
        int b=checkint(L,base,nargs,1,"tonumber");
        Str *s=checkstr(L,base,nargs,0,"tonumber");
        char *end; long long r=strtoll(s->s,&end,b);
        if(end==s->s){ RET(0,NIL); } else RET(0,mknum((double)r));
        return 1;
    }
    if(v.t==LT_NUM){ RET(0,v); return 1; }
    if(v.t==LT_STR){ double d;
        if(str2num(AS_STR(v)->s,AS_STR(v)->len,&d)) RET(0,mknum(d)); else RET(0,NIL);
        return 1; }
    RET(0,NIL); return 1;
}
LFN(f_type){ UNUSED_SELF; RET(0,cstrv(type_name(AR(0)))); return 1; }
LFN(f_rawlen){ UNUSED_SELF; RET(0,mknum((double)vm_len(AR(0)))); return 1; }
LFN(f_error){ UNUSED_SELF;
    Value v=AR(0);
    if(v.t==LT_STR && (nargs<2 || checknum(L,base,nargs,1,"error")!=0)){
        char b[1200]; Str *src=NULL; int line=luc_curline(L,&src);
        snprintf(b,sizeof b,"%s:%d: %s",src?src->s:"?",line,AS_STR(v)->s);
        luc_dg_user(b);
        luc_throw(cstrv(b));
    }
    luc_throw(v);
    return 0;
}
LFN(f_assert){ UNUSED_SELF;
    if(!truthy(AR(0))){
        Value m=AR(1);
        if(m.t==LT_NIL) luc_error("assertion failed!");
        luc_throw(m);
    }
    return nargs;
}
LFN(f_pcall){ UNUSED_SELF;
    if(nargs<1) luc_error("bad argument #1 to 'pcall' (value expected)");
    ErrJmp ej; ej.prev=V.errjmp; V.errjmp=&ej;
    ErrJmp *volatile savepj=luc_pcall_jb; luc_pcall_jb=&ej;
    volatile int savenci=L->nci, savetop=L->top;
    if(setjmp(ej.jb)==0){
        int n=vm_call(L,base,nargs-1,-1);
        V.errjmp=ej.prev; luc_pcall_jb=savepj;
        for(int i=n;i>0;i--) L->stack[base+i]=L->stack[base+i-1];
        L->stack[base]=mkbool(1);
        return n+1;
    }
    V.errjmp=ej.prev; luc_pcall_jb=savepj;
    L->nci=savenci; L->top=savetop;
    close_upvals(L,base);
    L->stack[base]=mkbool(0); L->stack[base+1]=V.errval;
    return 2;
}
LFN(f_select){ UNUSED_SELF;
    Value v=AR(0);
    if(v.t==LT_STR && AS_STR(v)->len==1 && AS_STR(v)->s[0]=='#'){
        RET(0,mknum((double)(nargs-1))); return 1;
    }
    int n=(int)checknum(L,base,nargs,0,"select");
    if(n<0) n=nargs+n;
    if(n<1) luc_error("bad argument #1 to 'select' (index out of range)");
    int cnt=nargs-n;
    if(cnt<0) cnt=0;
    for(int i=0;i<cnt;i++) L->stack[base+i]=L->stack[base+n+i];
    return cnt;
}
LFN(f_next){ UNUSED_SELF;
    Table *t=checktab(L,base,nargs,0,"next");
    Value k,v2;
    if(tab_next(t,AR(1),&k,&v2)){ RET(0,k); RET(1,v2); return 2; }
    RET(0,NIL); return 1;
}
LFN(f_inext){ UNUSED_SELF;
    Table *t=checktab(L,base,nargs,0,"ipairs");
    int i=(int)checknum(L,base,nargs,1,"ipairs")+1;
    Value v=tab_get(t,mknum((double)i));
    if(v.t==LT_NIL){ RET(0,NIL); return 1; }
    RET(0,mknum((double)i)); RET(1,v);
    return 2;
}
LFN(f_ipairs){ UNUSED_SELF;
    checktab(L,base,nargs,0,"ipairs");
    Value t=AR(0);
    RET(0,mkobj(LT_CFUNC,cfunc_new(f_inext,"inext",0)));
    RET(1,t); RET(2,mknum(0));
    return 3;
}
LFN(f_pairs){ UNUSED_SELF;
    checktab(L,base,nargs,0,"pairs");
    Value t=AR(0);
    RET(0,mkobj(LT_CFUNC,cfunc_new(f_next,"next",0)));
    RET(1,t); RET(2,NIL);
    return 3;
}
int f_unpack(LucState *L,int base,int nargs,CFunc *self){ UNUSED_SELF;
    Table *t=checktab(L,base,nargs,0,"unpack");
    int i = nargs>=2? checkint(L,base,nargs,1,"unpack") : 1;
    int j = nargs>=3? checkint(L,base,nargs,2,"unpack") : tab_len(t);
    if(t->o.type==LT_LIST && nargs<3) j=t->alen;
    int n=j-i+1; if(n<0) n=0;
    ensure_stack(L,base+n+8);
    for(int x=0;x<n;x++) L->stack[base+x]=tab_get(t,mknum((double)(i+x)));
    return n;
}
LFN(f_rawget){ UNUSED_SELF; RET(0,tab_get(checktab(L,base,nargs,0,"rawget"),AR(1))); return 1; }
LFN(f_rawset){ UNUSED_SELF; tab_set(checktab(L,base,nargs,0,"rawset"),AR(1),AR(2)); RET(0,AR(0)); return 1; }
LFN(f_rawequal){ UNUSED_SELF; RET(0,mkbool(val_rawequal(AR(0),AR(1)))); return 1; }
LFN(f_collectgarbage){ UNUSED_SELF; gc_collect(); RET(0,mknum((double)V.nalloc)); return 1; }

static Value lucL_aikern_module(void);   /* lanternl kernels, below */
static Value lucL_ffi_module(void);      /* lucffi: luc_ffi.c */
/* require loads third-party modules; system libs use import. */
LFN(f_require){ UNUSED_SELF;
    Str *name=checkstr(L,base,nargs,0,"require");
    Value key=mkobj(LT_STR,name);
    Value cached=tab_get(V.loaded,key);
    if(cached.t!=LT_NIL){ RET(0,cached); return 1; }
    if(strcmp(name->s,"json")==0||strcmp(name->s,"aikern")==0||strcmp(name->s,"lucffi")==0){
        Value m= name->s[0]=='j'? lucL_json_module() : name->s[0]=='a'? lucL_aikern_module() : lucL_ffi_module();
        tab_set(V.loaded,key,m);
        RET(0,m); return 1;
    }
    int len=0; char found[1024];
    char *src=find_module(name->s,&len,found,sizeof found);
    if(!src) luc_error("module '%s' not found\ncheck LUC_PATH or luc_modules/",name->s);
    int scratch=base+nargs+2;
    ensure_stack(L,scratch+16);
    Closure *cl=luc_compile(src,len,found);
    free(src);
    L->stack[scratch]=mkobj(LT_FUNC,cl);
    vm_call(L,scratch,0,1);
    Value res=L->stack[scratch];
    if(res.t==LT_NIL) res=mkbool(1);
    tab_set(V.loaded,key,res);
    RET(0,res); return 1;
}
/* import system libs; anything else falls back to saved/user libs (.luic pack or .luc). */
static Value libs_module(void);   /* libs helper below */
static Value import_saved(LucState *L,int base,int nargs,const char *name);
LFN(f_import){ UNUSED_SELF;
    Str *name=checkstr(L,base,nargs,0,"import");
    char keybuf[512]; snprintf(keybuf,sizeof keybuf,"system:%s",name->s);
    Value key=cstrv(keybuf);            /* own slot (not require) */
    if(strcmp(name->s,"nums")==0){
        Value nums=tab_get(V.loaded,key);
        if(nums.t!=LT_TABLE) luc_error("nums: built-in library is unavailable");
        luc_nums_bind(AS_TAB(nums));
        RET(0,nums); return 1;
    }
    Value cached=tab_get(V.loaded,key);
    if(cached.t!=LT_NIL){ RET(0,cached); return 1; }
    Value m=NIL;
    if(strcmp(name->s,"window")==0){
        m=lucL_window_module();         /* fails without SDL2 */
    }else if(strcmp(name->s,"json")==0){
        m=lucL_json_module();
    }else if(strcmp(name->s,"net")==0){
        m=lucL_net_module(L);
    }else if(strcmp(name->s,"discord")==0){
        int len=0; char found[1024];
        char *src=find_system_module(name->s,&len,found,sizeof found);
        if(!src) luc_error("module 'discord' not found\ninstall it with: luc install -p discord");
        int scratch=base+nargs+2;
        ensure_stack(L,scratch+16);
        Closure *cl=luc_compile(src,len,found);
        free(src);
        L->stack[scratch]=mkobj(LT_FUNC,cl);
        vm_call(L,scratch,0,1);
        m=L->stack[scratch];
        if(m.t==LT_NIL) m=mkbool(1);
    }else if(strcmp(name->s,"ai")==0){
        int len=0; char found[1024];
        char *src=find_system_module(name->s,&len,found,sizeof found);
        if(!src) luc_error("module 'ai' not found\ninstall it with: luc install -p ai");
        int scratch=base+nargs+2;
        ensure_stack(L,scratch+16);
        Closure *cl=luc_compile(src,len,found);
        free(src);
        L->stack[scratch]=mkobj(LT_FUNC,cl);
        vm_call(L,scratch,0,1);
        m=L->stack[scratch];
        if(m.t==LT_NIL) m=mkbool(1);
    }else if(strcmp(name->s,"libs")==0){
        m=libs_module();
    }else{
        char nm[256]; snprintf(nm,sizeof nm,"%s",name->s);
        m=import_saved(L,base,nargs,nm);
        if(m.t==LT_NIL)
            luc_error("module '%s' not found: it is not a system library (nums, window, ai, json, net, discord, libs)\n"
                      "and there is no %s.luic / %s.luc next to the script, in the current folder, luc_modules/, LUC_PATH\n"
                      "or the saved-libs folder (install one with: luc %s.luic)",
                      nm,nm,nm,nm);
    }
    tab_set(V.loaded,key,m);
    RET(0,m); return 1;
}
/* libs (make/get/pack/import-from) runtime. */

/* run src for 1 result (like f_require) */
static Value libs_run1(LucState *L,int base,int nargs,const char *src,int len,const char *found){
    int scratch=base+nargs+2;
    ensure_stack(L,scratch+16);
    Closure *cl=luc_compile(src,len,found);
    L->stack[scratch]=mkobj(LT_FUNC,cl);
    vm_call(L,scratch,0,1);
    return L->stack[scratch];
}

/* __get("part"): load lib part by MAKE name */
LFN(f_get){ UNUSED_SELF;
    Str *name=checkstr(L,base,nargs,0,"get");
    int len=0; char found[1024];
    char *src=find_module(name->s,&len,found,sizeof found);
    if(!src) luc_error("get: part '%s' not found (looked for %s.luc next to the script, in cwd, luc_modules/ and LUC_PATH)",name->s,name->s);
    char mk[256];
    if(!part_make_name(found,mk,sizeof mk) || strcmp(mk,name->s)!=0){
        char msg[640];
        if(!part_make_name(found,mk,sizeof mk))
            snprintf(msg,sizeof msg,"get: '%s' is not a lib part (its first line is not 'make %s')",found,name->s);
        else snprintf(msg,sizeof msg,"get: '%s' declares 'make %s', not 'make %s' (rename the file or the make line)",found,mk,name->s);
        free(src);
        luc_error("%s",msg);
    }
    char keybuf[1152]; snprintf(keybuf,sizeof keybuf,"get:%s",found);
    Value key=cstrv(keybuf);
    Value cached=tab_get(V.loaded,key);
    if(cached.t!=LT_NIL){ free(src); RET(0,cached); return 1; }
    Value res=libs_run1(L,base,nargs,src,len,found);
    free(src);
    if(res.t!=LT_TABLE && res.t!=LT_LIST)
        luc_error("get: part '%s' did not return a table",name->s);
    tab_set(V.loaded,key,res);
    RET(0,res); return 1;
}

/* __pack: bundle part sources into <lib>.luic */
LFN(f_pack){ UNUSED_SELF;
    Str *lib=checkstr(L,base,nargs,0,"pack");
    Table *parts=checktab(L,base,nargs,1,"pack");
    int n=tab_len(parts);
    if(n<1) luc_error("pack: nothing to bundle (get some parts first: get a, b then pack %s)",lib->s);
    if(n>4096) luc_error("pack: too many parts (%d)",n);
    char **srcs=(char**)lmalloc(sizeof(char*)*(size_t)n);
    int *lens=(int*)lmalloc(sizeof(int)*(size_t)n);
    int got=0;
    for(int i=0;i<n;i++){
        Value v=tab_get(parts,mknum((double)(i+1)));
        if(v.t!=LT_STR){
            for(int k=0;k<got;k++) free(srcs[k]);
            free(srcs); free(lens);
            luc_error("pack: part name #%d must be a string",i+1);
        }
        Str *pn=AS_STR(v);
        int len=0; char found[1024];
        char *src=find_module(pn->s,&len,found,sizeof found);
        char mk[256]; int okmk=src && part_make_name(found,mk,sizeof mk) && !strcmp(mk,pn->s);
        if(!okmk){
            if(src) free(src);
            for(int k=0;k<got;k++) free(srcs[k]);
            free(srcs); free(lens);
            if(!src) luc_error("pack: part '%s' not found",pn->s);
            luc_error("pack: '%s' is not 'make %s'",found,pn->s);
        }
        srcs[got]=src; lens[got]=len; got++;
    }
    const char *sd=luc_scriptdir();
    char outp[1024];
    if(sd&&*sd){
        char sep=(sd[strlen(sd)-1]!='/'&&sd[strlen(sd)-1]!='\\')?'/':0;
        if(sep) snprintf(outp,sizeof outp,"%s/%s.luic",sd,lib->s);
        else snprintf(outp,sizeof outp,"%s%s.luic",sd,lib->s);
    } else snprintf(outp,sizeof outp,"%s.luic",lib->s);
    FILE *f=fopen(outp,"wb");
    if(!f){
        for(int k=0;k<got;k++) free(srcs[k]);
        free(srcs); free(lens);
        luc_error("pack: cannot write '%s'",outp);
    }
    fprintf(f,"!luic1\nlib %s\nparts %d\n",lib->s,n);
    for(int i=0;i<n;i++){
        Value v=tab_get(parts,mknum((double)(i+1)));
        fprintf(f,"==== %s %d\n",AS_STR(v)->s,lens[i]);
        if(lens[i]) fwrite(srcs[i],1,(size_t)lens[i],f);
        fputc('\n',f);
        free(srcs[i]);
    }
    fclose(f);
    free(srcs); free(lens);
    printf("[pack] %d part(s) -> %s\n",n,outp);
    RET(0,cstrv(outp)); return 1;
}

typedef struct { char *name; const char *src; int len; } PackPart;
static void pack_abort(PackPart *pp,int n,const char *fmt,const char *a);

/* parse .luic buffer (sources point inside) */
static int pack_parse(const char *lib,char *src,int len,PackPart **out,int *nout){
    const char *p=src,*end=src+len;
    char line[512];
    int cap=16, n=0;
    PackPart *pp=(PackPart*)lmalloc(sizeof(PackPart)*(size_t)cap);
#define NEXTLINE() do{ size_t n_=0; while(p<end&&*p!='\n'&&*p!='\r'){ if(n_+1<sizeof line) line[n_]=*p; n_++; p++; } line[n_<sizeof line?n_:sizeof line-1]=0; while(p<end&&(*p=='\n'||*p=='\r')) p++; }while(0)
    NEXTLINE();
    if(strcmp(line,"!luic1")!=0){ pack_abort(pp,0,"bad pack (not a .luic file)",""); }
    NEXTLINE();
    if(strncmp(line,"lib ",4)!=0||strcmp(line+4,lib)!=0){ pack_abort(pp,0,"pack is for lib '%s'",line+4); }
    NEXTLINE();
    int want=0;
    if(sscanf(line,"parts %d",&want)!=1||want<1||want>4096){ pack_abort(pp,0,"bad pack manifest",""); }
    while(n<want){
        if(n==cap){ cap*=2; pp=(PackPart*)lrealloc(pp,sizeof(PackPart)*(size_t)cap); }
        NEXTLINE();
        char pn[256]; int blen=-1;
        if(sscanf(line,"==== %255s %d",pn,&blen)!=2||blen<0||p+blen>end){ pack_abort(pp,n,"bad pack part header",""); }
        { int ok=pn[0]&&(isalpha((unsigned char)pn[0])||pn[0]=='_');
          for(int i=1;pn[i]&&ok;i++) ok=isalnum((unsigned char)pn[i])||pn[i]=='_';
          if(!ok){ pack_abort(pp,n,"bad pack part name",""); } }
        pp[n].name=(char*)lmalloc(strlen(pn)+1); memcpy(pp[n].name,pn,strlen(pn)+1);
        pp[n].src=p; pp[n].len=blen;
        p+=blen;
        if(p<end&&*p=='\r') p++;
        if(p<end&&*p=='\n') p++; else { pack_abort(pp,n,"bad pack body",""); }
        n++;
    }
#undef NEXTLINE
    *out=pp; *nout=n; return 1;
}

static void pack_parts_free(PackPart *pp,int n){ for(int i=0;i<n;i++) free(pp[i].name); free(pp); }

/* free parts, then throw (pack_parse errors) */
static void pack_abort(PackPart *pp,int n,const char *fmt,const char *a){
    pack_parts_free(pp,n);
    luc_error(fmt,a);
}

/* import <lib> for non-system libs: <lib>.luic -> table of its parts, <lib>.luc -> its return value.
   Searches script dir, cwd, luc_modules/, LUC_PATH and the saved-libs folder (see find_pack/find_module).
   Returns NIL when nothing is found. */
static Value import_saved(LucState *L,int base,int nargs,const char *name){
    int plen=0; char pfound[1024];
    char *psrc=find_pack(name,&plen,pfound,sizeof pfound);
    if(psrc){
        PackPart *pp=NULL; int np=0;
        pack_parse(name,psrc,plen,&pp,&np);
        Table *t=tab_new(0);
        Value tv=mkobj(LT_TABLE,t);
        char tk[1152]; snprintf(tk,sizeof tk,"savedpack:%s",pfound);
        tab_set(V.loaded,cstrv(tk),tv);          /* root it while parts run */
        for(int i=0;i<np;i++){
            char keybuf[1408]; snprintf(keybuf,sizeof keybuf,"packpart:%s#%s",pfound,pp[i].name);
            Value key=cstrv(keybuf);
            Value part=tab_get(V.loaded,key);
            if(part.t==LT_NIL){
                part=libs_run1(L,base,nargs,pp[i].src,pp[i].len,pfound);
                if(part.t!=LT_TABLE && part.t!=LT_LIST){
                    char pn[256]; snprintf(pn,sizeof pn,"%s",pp[i].name);
                    pack_parts_free(pp,np); free(psrc);
                    luc_error("lib '%s': part '%s' did not return a table",name,pn);
                }
                tab_set(V.loaded,key,part);
            }
            tab_set(t,cstrv(pp[i].name),part);
        }
        pack_parts_free(pp,np); free(psrc);
        return tv;
    }
    {
        int len=0; char found[1024];
        char *src=find_module(name,&len,found,sizeof found);
        if(!src) return NIL;
        char keybuf[1152]; snprintf(keybuf,sizeof keybuf,"filemod:%s",found);
        Value key=cstrv(keybuf);
        Value rv=tab_get(V.loaded,key);
        if(rv.t==LT_NIL){
            rv=libs_run1(L,base,nargs,src,len,found);
            if(rv.t==LT_NIL) rv=mkbool(1);
            tab_set(V.loaded,key,rv);
        }
        free(src);
        return rv;
    }
}

/* __import_from: part table or symbol. */
LFN(f_import_from){ UNUSED_SELF;
    Str *lib=checkstr(L,base,nargs,0,"import-from");
    Str *sym=checkstr(L,base,nargs,1,"import-from");
    int plen=0; char pfound[1024];
    char *psrc=find_pack(lib->s,&plen,pfound,sizeof pfound);
    if(psrc){
        PackPart *pp=NULL; int np=0;
        pack_parse(lib->s,psrc,plen,&pp,&np);
        /* phase 1: sym is a part name */
        for(int i=0;i<np;i++) if(!strcmp(pp[i].name,sym->s)){
            char keybuf[1408]; snprintf(keybuf,sizeof keybuf,"packpart:%s#%s",pfound,pp[i].name);
            Value key=cstrv(keybuf);
            Value cached=tab_get(V.loaded,key);
            if(cached.t==LT_NIL){
                Value res=libs_run1(L,base,nargs,pp[i].src,pp[i].len,pfound);
                if(res.t!=LT_TABLE && res.t!=LT_LIST){
                    char pn[256]; snprintf(pn,sizeof pn,"%s",pp[i].name);   /* copy before freeing pp */
                    pack_parts_free(pp,np); free(psrc);
                    luc_error("lib '%s': part '%s' did not return a table",lib->s,pn); }
                tab_set(V.loaded,key,res);
                cached=res;
            }
            pack_parts_free(pp,np); free(psrc);
            RET(0,cached); return 1;
        }
        /* phase 2: sym inside one part table */
        int hits=0, hitat=-1; Value hitv=NIL;
        for(int i=0;i<np;i++){
            char keybuf[1408]; snprintf(keybuf,sizeof keybuf,"packpart:%s#%s",pfound,pp[i].name);
            Value key=cstrv(keybuf);
            Value t=tab_get(V.loaded,key);
            if(t.t==LT_NIL){
                t=libs_run1(L,base,nargs,pp[i].src,pp[i].len,pfound);
                if(t.t!=LT_TABLE && t.t!=LT_LIST){
                    char pn[256]; snprintf(pn,sizeof pn,"%s",pp[i].name);   /* copy before freeing pp */
                    pack_parts_free(pp,np); free(psrc);
                    luc_error("lib '%s': part '%s' did not return a table",lib->s,pn); }
                tab_set(V.loaded,key,t);
            }
            if(t.t==LT_TABLE || t.t==LT_LIST){
                Value v=tab_get(AS_TAB(t),mkobj(LT_STR,sym));
                if(v.t!=LT_NIL){ hits++; hitat=i; hitv=v; }
            }
        }
        pack_parts_free(pp,np); free(psrc);
        if(hits==1){ RET(0,hitv); return 1; }
        if(hits>1) luc_error("lib '%s': '%s' is ambiguous (in %d parts) - import the part and index it",lib->s,sym->s,hits);
        { char parts[512]; parts[0]=0; luc_error("lib '%s' has no '%s'",lib->s,sym->s); (void)hitat; }
    }
    /* lone <lib>.luc file */
    {
        int len=0; char found[1024];
        char *src=find_module(lib->s,&len,found,sizeof found);
        if(!src) luc_error("lib '%s' not found (looked for %s.luic and %s.luc next to the script, in cwd, luc_modules/ and LUC_PATH)",lib->s,lib->s,lib->s);
        char keybuf[1152]; snprintf(keybuf,sizeof keybuf,"filemod:%s",found);
        Value key=cstrv(keybuf);
        Value rv=tab_get(V.loaded,key);
        if(rv.t==LT_NIL){
            rv=libs_run1(L,base,nargs,src,len,found);
            if(rv.t==LT_NIL) rv=mkbool(1);
            tab_set(V.loaded,key,rv);
        }
        free(src);
        char mk[256]; const char *eff=lib->s;
        char fbase[256];
        if(part_make_name(found,mk,sizeof mk)) eff=mk;
        else { const char *b=found+strlen(found); while(b>found&&b[-1]!='/'&&b[-1]!='\\') b--;
               size_t n=strlen(b); if(n>4&&!strcmp(b+n-4,".luc")) n-=4;
               if(n<sizeof fbase){ memcpy(fbase,b,n); fbase[n]=0; eff=fbase; } }
        if(!strcmp(sym->s,eff)){ RET(0,rv); return 1; }
        if((rv.t==LT_TABLE||rv.t==LT_LIST)){
            Value v=tab_get(AS_TAB(rv),mkobj(LT_STR,sym));
            if(v.t!=LT_NIL){ RET(0,v); return 1; }
        }
        luc_error("lib '%s' has no '%s'",lib->s,sym->s);
    }
    RET(0,NIL); return 1;
}
/* libs module: user-lib toolkit. */
static void lib_basename(const char *found,char *out,size_t cap){
    const char *b=found+strlen(found);
    while(b>found&&b[-1]!='/'&&b[-1]!='\\') b--;
    size_t n=strlen(b); if(n>4&&!strcmp(b+n-4,".luc")) n-=4;
    if(n>=cap) n=cap-1; memcpy(out,b,n); out[n]=0;
}

/* libs.info("lib") -> {name, kind, path, parts} */
LFN(f_libs_info){ UNUSED_SELF;
    Str *lib=checkstr(L,base,nargs,0,"info");
    Table *t=tab_new(0);
    tab_set(t,cstrv("name"),mkobj(LT_STR,lib));
    Table *pl=tab_new(1);
    int plen=0; char pfound[1024];
    char *psrc=find_pack(lib->s,&plen,pfound,sizeof pfound);
    if(psrc){
        PackPart *pp=NULL; int np=0;
        pack_parse(lib->s,psrc,plen,&pp,&np);
        tab_set(t,cstrv("kind"),cstrv("pack"));
        tab_set(t,cstrv("path"),cstrv(pfound));
        for(int i=0;i<np;i++) list_push(pl,cstrv(pp[i].name));
        pack_parts_free(pp,np); free(psrc);
    } else {
        int len=0; char found[1024];
        char *src=find_module(lib->s,&len,found,sizeof found);
        if(!src) luc_error("libs.info: lib '%s' not found (looked for %s.luic and %s.luc next to the script, in cwd, luc_modules/ and LUC_PATH)",lib->s,lib->s,lib->s);
        free(src);
        char mk[256];
        tab_set(t,cstrv("path"),cstrv(found));
        if(part_make_name(found,mk,sizeof mk)){ tab_set(t,cstrv("kind"),cstrv("part")); list_push(pl,cstrv(mk)); }
        else { char base[256]; lib_basename(found,base,sizeof base); tab_set(t,cstrv("kind"),cstrv("file")); list_push(pl,cstrv(base)); }
    }
    tab_set(t,cstrv("parts"),mkobj(LT_LIST,pl));
    RET(0,mkobj(LT_TABLE,t)); return 1;
}

/* libs.has: lookup without running code */
LFN(f_libs_has){ UNUSED_SELF;
    Str *lib=checkstr(L,base,nargs,0,"has");
    Str *sym=checkstr(L,base,nargs,1,"has");
    int plen=0; char pfound[1024];
    char *psrc=find_pack(lib->s,&plen,pfound,sizeof pfound);
    if(psrc){
        PackPart *pp=NULL; int np=0;
        pack_parse(lib->s,psrc,plen,&pp,&np);
        int hit=0;
        for(int i=0;i<np;i++) if(!strcmp(pp[i].name,sym->s)) hit=1;
        pack_parts_free(pp,np); free(psrc);
        RET(0,mkbool(hit)); return 1;
    }
    int len=0; char found[1024];
    char *src=find_module(lib->s,&len,found,sizeof found);
    if(!src){ RET(0,mkbool(0)); return 1; }
    free(src);
    char mk[256]; int hit=0;
    if(part_make_name(found,mk,sizeof mk)) hit=!strcmp(mk,sym->s);
    else { char base[256]; lib_basename(found,base,sizeof base); hit=!strcmp(base,sym->s); }
    RET(0,mkbool(hit)); return 1;
}

/* libs.reload: drop cache so next get re-runs file */
LFN(f_libs_reload){ UNUSED_SELF;
    Str *name=checkstr(L,base,nargs,0,"reload");
    int len=0; char found[1024];
    char *src=find_module(name->s,&len,found,sizeof found);
    if(!src) luc_error("libs.reload: '%s' not found",name->s);
    free(src);
    char keybuf[1152];
    snprintf(keybuf,sizeof keybuf,"get:%s",found);
    tab_set(V.loaded,cstrv(keybuf),NIL);
    snprintf(keybuf,sizeof keybuf,"filemod:%s",found);
    tab_set(V.loaded,cstrv(keybuf),NIL);
    RET(0,mkbool(1)); return 1;
}

static Value libs_module(void){
    Table *t=tab_new(0);
    tab_set(t,cstrv("version"),cstrv("0.2"));
    reg(t,"info",f_libs_info);
    reg(t,"has",f_libs_has);
    reg(t,"reload",f_libs_reload);
    return mkobj(LT_TABLE,t);
}
LFN(f_setmetatable){ UNUSED_SELF;
    Value t=AR(0);
    if(t.t!=LT_TABLE && t.t!=LT_LIST)
        luc_error("bad argument #1 to 'setmetatable' (table expected)");
    Table *mt=NULL;
    if(AR(1).t==LT_TABLE || AR(1).t==LT_LIST) mt=AS_TAB(AR(1));
    AS_TAB(t)->meta=mt;
    RET(0,t); return 1;
}
LFN(f_getmetatable){ UNUSED_SELF;
    Value t=AR(0);
    if((t.t!=LT_TABLE && t.t!=LT_LIST) || !AS_TAB(t)->meta){ RET(0,NIL); return 1; }
    RET(0,mkobj(t.t,AS_TAB(t)->meta)); return 1;
}
LFN(f_xpcall){ UNUSED_SELF;
    if(nargs<2) luc_error("bad argument #2 to 'xpcall' (value expected)");
    Value h=AR(1);
    int na=nargs-2;
    int scratch=base+nargs+2;
    ensure_stack(L,scratch+na+32);
    L->stack[scratch]=AR(0);
    for(int i=0;i<na;i++) L->stack[scratch+1+i]=L->stack[base+2+i];
    ErrJmp ej; ej.prev=V.errjmp; V.errjmp=&ej;
    ErrJmp *volatile savepj=luc_pcall_jb; luc_pcall_jb=&ej;
    volatile int savenci=L->nci, savetop=L->top;
    if(setjmp(ej.jb)==0){
        int n=vm_call(L,scratch,na,-1);
        V.errjmp=ej.prev; luc_pcall_jb=savepj;
        for(int i=n-1;i>=0;i--) L->stack[base+1+i]=L->stack[scratch+i];
        L->stack[base]=mkbool(1);
        return n+1;
    }
    V.errjmp=ej.prev; luc_pcall_jb=savepj;
    L->nci=savenci; L->top=savetop;
    close_upvals(L,scratch);
    Value err=V.errval;
    ErrJmp hj; hj.prev=V.errjmp; V.errjmp=&hj;
    Value hres=err;
    if(setjmp(hj.jb)==0){
        L->stack[scratch]=h; L->stack[scratch+1]=err;
        vm_call(L,scratch,1,1);
        hres=L->stack[scratch];
    } else {
        L->nci=savenci; L->top=savetop;
        hres=cstrv("error in error handling");
    }
    V.errjmp=hj.prev;
    L->stack[base]=mkbool(0); L->stack[base+1]=hres;
    return 2;
}

/* ---- presets: create preset NAME() ... end -----------------------------------------
   __preset(name, [k1, v1, ...]) builds the object:
     page1()            -> a fresh table { key = value, ... } (page1({ title = "x" }) overrides)
     page1.add(k, v)    add a line, or change it when the key is already there
     page1.remove(k)    remove the line with that key (remove(k, v): only if the value is v)
     page1.remove(n)    remove line n (1 = first line)
     page1.get(k)  page1.keys()  page1.count()   preset.page1 = the same object
   Store S = { "k": list, "v": list, "name": str, "obj": object }; every method keeps S in up[0]. */
static Table *pre_S(CFunc *self){ return AS_TAB(self->up[0]); }
static Table *pre_K(Table *S){ return AS_TAB(tab_get(S,cstrv("k"))); }
static Table *pre_V(Table *S){ return AS_TAB(tab_get(S,cstrv("v"))); }
/* colon form page1:add(...) passes the object first: skip it */
static int pre_first(LucState *L,int base,int nargs,Table *S){
    Value o=tab_get(S,cstrv("obj"));
    if(nargs>0 && AR(0).t==LT_TABLE && o.t==LT_TABLE && AS_TAB(AR(0))==AS_TAB(o)) return 1;
    return 0;
}
static int pre_find(Table *K,Value key){
    for(int i=0;i<K->alen;i++) if(val_rawequal(K->arr[i],key)) return i;
    return -1;
}
static int pre_same(Value a,Value b){
    if(val_rawequal(a,b)) return 1;
    if((a.t==LT_STR||a.t==LT_NUM)&&(b.t==LT_STR||b.t==LT_NUM)){
        Str *x=tostr(a),*y=tostr(b);
        return x->len==y->len && !memcmp(x->s,y->s,(size_t)x->len);
    }
    return 0;
}
static void pre_delete(Table *T,int i){
    memmove(T->arr+i,T->arr+i+1,sizeof(Value)*(size_t)(T->alen-i-1));
    T->alen--; T->ver++;
}
static const char *pre_name(Table *S){
    Value n=tab_get(S,cstrv("name"));
    return n.t==LT_STR?AS_STR(n)->s:"?";
}
LFN(f_preset_call){
    Table *S=pre_S(self),*K=pre_K(S),*V2=pre_V(S);
    Table *out=tab_new(0);
    RET(0,mkobj(LT_TABLE,out));
    for(int i=0;i<K->alen;i++) tab_set(out,K->arr[i],V2->arr[i]);
    if(nargs>=2 && AR(1).t==LT_TABLE){                 /* page1({ "title": "x" }) */
        Value k=NIL,ok,ov;
        while(tab_next(AS_TAB(AR(1)),k,&ok,&ov)){ tab_set(out,ok,ov); k=ok; }
    }else if(nargs>=2 && AR(1).t!=LT_NIL)
        luc_error("preset %s(...): pass a table of changes, e.g. %s({ \"title\": \"x\" })",pre_name(S),pre_name(S));
    return 1;
}
LFN(f_preset_add){
    Table *S=pre_S(self),*K=pre_K(S),*V2=pre_V(S);
    int a=pre_first(L,base,nargs,S);
    if(nargs-a<2) luc_error("%s.add(key, value): needs a key and a value",pre_name(S));
    Value k=AR(a),v=AR(a+1);
    if(k.t!=LT_STR&&k.t!=LT_NUM) luc_error("%s.add: the key must be text or a number",pre_name(S));
    int i=pre_find(K,k);
    if(i>=0){ V2->arr[i]=v; V2->ver++; }
    else { list_push(K,k); list_push(V2,v); }
    RET(0,mkbool(1)); return 1;
}
LFN(f_preset_remove){
    Table *S=pre_S(self),*K=pre_K(S),*V2=pre_V(S);
    int a=pre_first(L,base,nargs,S);
    if(nargs-a<1) luc_error("%s.remove(key) or %s.remove(line number)",pre_name(S),pre_name(S));
    Value k=AR(a);
    int i=-1;
    if(k.t==LT_NUM && nargs-a==1 && pre_find(K,k)<0){       /* remove(2) = line 2 */
        double n=k.u.n;
        if(n!=floor(n)) luc_error("%s.remove: line number must be a whole number",pre_name(S));
        if(n>=1 && n<=K->alen) i=(int)n-1;
    }else{
        i=pre_find(K,k);
        if(i<0 && k.t==LT_STR){                              /* "Sword" also finds key 50 written as text */
            for(int j=0;j<K->alen;j++) if(pre_same(K->arr[j],k)){ i=j; break; }
        }
        if(i>=0 && nargs-a>=2 && !pre_same(V2->arr[i],AR(a+1))) i=-1;
    }
    if(i<0){ RET(0,mkbool(0)); return 1; }
    pre_delete(K,i); pre_delete(V2,i);
    RET(0,mkbool(1)); return 1;
}
LFN(f_preset_get){
    Table *S=pre_S(self),*K=pre_K(S),*V2=pre_V(S);
    int a=pre_first(L,base,nargs,S);
    int i=nargs>a?pre_find(K,AR(a)):-1;
    if(i<0 && nargs>a && AR(a).t==LT_STR)
        for(int j=0;j<K->alen;j++) if(pre_same(K->arr[j],AR(a))){ i=j; break; }
    if(i<0){ RET(0,nargs>a+1?AR(a+1):NIL); return 1; }
    RET(0,V2->arr[i]); return 1;
}
LFN(f_preset_keys){
    Table *S=pre_S(self),*K=pre_K(S);
    Table *out=tab_new(1);
    RET(0,mkobj(LT_LIST,out));
    for(int i=0;i<K->alen;i++) list_push(out,K->arr[i]);
    (void)nargs; return 1;
}
LFN(f_preset_count){
    Table *S=pre_S(self);
    (void)nargs; RET(0,mknum((double)pre_K(S)->alen)); return 1;
}
LFN(f_preset_tostring){
    Table *S=pre_S(self);
    char b[160]; int n=snprintf(b,sizeof b,"preset %s (%d lines)",pre_name(S),pre_K(S)->alen);
    (void)nargs; RET(0,strv(b,n)); return 1;
}
static Value pre_fn(CFn fn,const char *name,Value S){
    CFunc *c=cfunc_new(fn,name,1); c->up[0]=S;
    return mkobj(LT_CFUNC,c);
}
LFN(f_preset){ UNUSED_SELF;
    Str *name=checkstr(L,base,nargs,0,"__preset");
    if(nargs<2||AR(1).t!=LT_LIST) luc_error("__preset: internal call needs (name, list)");
    Table *src=AS_TAB(AR(1));
    ensure_stack(L,base+nargs+8);
    Table *S=tab_new(0);
    Value Sv=mkobj(LT_TABLE,S);
    L->stack[base+nargs+1]=Sv;                     /* keep reachable while building */
    Table *K=tab_new(1),*V2=tab_new(1);
    tab_set(S,cstrv("k"),mkobj(LT_LIST,K));
    tab_set(S,cstrv("v"),mkobj(LT_LIST,V2));
    tab_set(S,cstrv("name"),mkobj(LT_STR,name));
    for(int i=0;i+1<src->alen;i+=2){
        int j=pre_find(K,src->arr[i]);
        if(j>=0) V2->arr[j]=src->arr[i+1];         /* same key twice: last one wins */
        else { list_push(K,src->arr[i]); list_push(V2,src->arr[i+1]); }
    }
    Table *obj=tab_new(0);
    Value ov=mkobj(LT_TABLE,obj);
    L->stack[base+nargs+2]=ov;
    tab_set(S,cstrv("obj"),ov);
    tab_set(obj,cstrv("add"),pre_fn(f_preset_add,"add",Sv));
    tab_set(obj,cstrv("remove"),pre_fn(f_preset_remove,"remove",Sv));
    tab_set(obj,cstrv("get"),pre_fn(f_preset_get,"get",Sv));
    tab_set(obj,cstrv("keys"),pre_fn(f_preset_keys,"keys",Sv));
    tab_set(obj,cstrv("count"),pre_fn(f_preset_count,"count",Sv));
    tab_set(obj,cstrv("name"),mkobj(LT_STR,name));
    Table *mt=tab_new(0);
    L->stack[base+nargs+3]=mkobj(LT_TABLE,mt);
    tab_set(mt,cstrv("__call"),pre_fn(f_preset_call,"preset",Sv));
    tab_set(mt,cstrv("__tostring"),pre_fn(f_preset_tostring,"__tostring",Sv));
    obj->meta=mt;
    /* global registry: preset.NAME */
    Value reg=tab_get(V.globals,cstrv("preset"));
    if(reg.t!=LT_TABLE){
        Table *r=tab_new(0); reg=mkobj(LT_TABLE,r);
        tab_set(V.globals,cstrv("preset"),reg);
    }
    tab_set(AS_TAB(reg),mkobj(LT_STR,name),ov);
    /* __presets: same objects, used by connect(preset.name()) */
    Value hid=tab_get(V.globals,cstrv("__presets"));
    if(hid.t!=LT_TABLE){ hid=mkobj(LT_TABLE,tab_new(0)); tab_set(V.globals,cstrv("__presets"),hid); }
    tab_set(AS_TAB(hid),mkobj(LT_STR,name),ov);
    RET(0,ov); return 1;
}

/* connect(function.f()) ran while f did not exist yet (e.g. inside a function that was
   called before 'create function f') */
LFN(f_connect_missing){ UNUSED_SELF;
    Str *n=checkstr(L,base,nargs,0,"connect");
    int line=nargs>1&&AR(1).t==LT_NUM?(int)AR(1).u.n:0;
    luc_error("connect(function.%s()) on line %d: function %s is not created yet "
              "(its 'create function %s' line has not run)",n->s,line,n->s,n->s);
    return 0;
}

void lucL_open_base(void){
    Table *g=V.globals;
    reg(g,"print",f_print);          reg(g,"tostring",f_tostring);
    reg(g,"tonumber",f_tonumber);    reg(g,"type",f_type);
    reg(g,"ipairs",f_ipairs);        reg(g,"pairs",f_pairs);
    reg(g,"next",f_next);            reg(g,"select",f_select);
    reg(g,"error",f_error);          reg(g,"assert",f_assert);
    reg(g,"pcall",f_pcall);          reg(g,"unpack",f_unpack);
    reg(g,"rawget",f_rawget);        reg(g,"rawset",f_rawset);
    reg(g,"rawequal",f_rawequal);    reg(g,"rawlen",f_rawlen);
    reg(g,"collectgarbage",f_collectgarbage);
    reg(g,"require",f_require);
    reg(g,"__import",f_import);
    reg(g,"__get",f_get);
    reg(g,"__pack",f_pack);
    reg(g,"__preset",f_preset);
    reg(g,"__connect_missing",f_connect_missing);
    reg(g,"__import_from",f_import_from);
    reg(g,"setmetatable",f_setmetatable);
    reg(g,"getmetatable",f_getmetatable);
    reg(g,"xpcall",f_xpcall);
    tab_set(g,cstrv("_VERSION"),cstrv(LUC_VERSION));
    tab_set(g,cstrv("_G"),mkobj(LT_TABLE,g));
    tab_set(g,cstrv("package"),mkobj(LT_TABLE,V.loaded));
}


/* luc_lib_buffer.c */
/* buffer lib (binary data) */
/* buffer */
static void bufrange(Buffer *b,int off,int n){
    if(off<0||n<0||off>b->len-n)
        luc_error("buffer access out of bounds (offset %d, %d byte(s), size %d)",off,n,b->len);
}
LFN(f_buf_create){ UNUSED_SELF;
    int n=checkint(L,base,nargs,0,"create");
    if(n<0) luc_error("buffer.create: size must be non-negative");
    RET(0,mkobj(LT_BUFFER,buf_new(n))); return 1;
}
LFN(f_buf_fromstring){ UNUSED_SELF;
    Str *s=checkstr(L,base,nargs,0,"fromstring");
    Buffer *b=buf_new(s->len);
    memcpy(b->b,s->s,(size_t)s->len);
    RET(0,mkobj(LT_BUFFER,b)); return 1;
}
LFN(f_buf_tostring){ UNUSED_SELF;
    Buffer *b=checkbuf(L,base,nargs,0,"tostring");
    RET(0,strv((char*)b->b,b->len)); return 1;
}
LFN(f_buf_len){ UNUSED_SELF;
    RET(0,mknum((double)checkbuf(L,base,nargs,0,"len")->len)); return 1;
}
LFN(f_buf_fill){ UNUSED_SELF;
    Buffer *b=checkbuf(L,base,nargs,0,"fill");
    int off=checkint(L,base,nargs,1,"fill");
    int val=checkint(L,base,nargs,2,"fill");
    int cnt=nargs>=4?checkint(L,base,nargs,3,"fill"):b->len-off;
    bufrange(b,off,cnt);
    memset(b->b+off,val&0xFF,(size_t)cnt);
    return 0;
}
LFN(f_buf_copy){ UNUSED_SELF;
    Buffer *d=checkbuf(L,base,nargs,0,"copy");
    int doff=checkint(L,base,nargs,1,"copy");
    Buffer *s=checkbuf(L,base,nargs,2,"copy");
    int soff=nargs>=4?checkint(L,base,nargs,3,"copy"):0;
    int cnt =nargs>=5?checkint(L,base,nargs,4,"copy"):s->len-soff;
    bufrange(s,soff,cnt); bufrange(d,doff,cnt);
    memmove(d->b+doff,s->b+soff,(size_t)cnt);
    return 0;
}
#define BUFRD(nm,ctype,sz,conv) LFN(nm){ UNUSED_SELF;                      \
    Buffer *b=checkbuf(L,base,nargs,0,"read");                             \
    int off=checkint(L,base,nargs,1,"read");                               \
    bufrange(b,off,sz);                                                    \
    ctype x; memcpy(&x,b->b+off,sz);                                       \
    RET(0,mknum((double)(conv)));  return 1; }
#define BUFWR(nm,ctype,sz,cast) LFN(nm){ UNUSED_SELF;                      \
    Buffer *b=checkbuf(L,base,nargs,0,"write");                            \
    int off=checkint(L,base,nargs,1,"write");                              \
    double d=checknum(L,base,nargs,2,"write");                             \
    bufrange(b,off,sz);                                                    \
    ctype x=(ctype)(cast); memcpy(b->b+off,&x,sz); return 0; }

BUFRD(f_buf_readu8 ,uint8_t ,1,x) BUFRD(f_buf_readi8 ,int8_t ,1,x)
BUFRD(f_buf_readu16,uint16_t,2,x) BUFRD(f_buf_readi16,int16_t,2,x)
BUFRD(f_buf_readu32,uint32_t,4,x) BUFRD(f_buf_readi32,int32_t,4,x)
BUFRD(f_buf_readf32,float   ,4,x) BUFRD(f_buf_readf64,double ,8,x)
BUFWR(f_buf_writeu8 ,uint8_t ,1,(int64_t)d) BUFWR(f_buf_writei8 ,int8_t ,1,(int64_t)d)
BUFWR(f_buf_writeu16,uint16_t,2,(int64_t)d) BUFWR(f_buf_writei16,int16_t,2,(int64_t)d)
BUFWR(f_buf_writeu32,uint32_t,4,(int64_t)d) BUFWR(f_buf_writei32,int32_t,4,(int64_t)d)
BUFWR(f_buf_writef32,float   ,4,d)          BUFWR(f_buf_writef64,double ,8,d)

LFN(f_buf_writestring){ UNUSED_SELF;
    Buffer *b=checkbuf(L,base,nargs,0,"writestring");
    int off=checkint(L,base,nargs,1,"writestring");
    Str *s=checkstr(L,base,nargs,2,"writestring");
    int n=nargs>=4?checkint(L,base,nargs,3,"writestring"):s->len;
    if(n>s->len) n=s->len;
    bufrange(b,off,n);
    memcpy(b->b+off,s->s,(size_t)n);
    return 0;
}
LFN(f_buf_readstring){ UNUSED_SELF;
    Buffer *b=checkbuf(L,base,nargs,0,"readstring");
    int off=checkint(L,base,nargs,1,"readstring");
    int n=nargs>=3?checkint(L,base,nargs,2,"readstring"):b->len-off;
    bufrange(b,off,n);
    RET(0,strv((char*)b->b+off,n)); return 1;
}
LFN(f_buf_writehex){ UNUSED_SELF;
    Buffer *b=checkbuf(L,base,nargs,0,"writehex");
    int off=checkint(L,base,nargs,1,"writehex");
    Str *h=checkstr(L,base,nargs,2,"writehex");
    if(h->len%2) luc_error("buffer.writehex: hex string must have even length");
    int n=h->len/2;
    bufrange(b,off,n);
    for(int i=0;i<n;i++){
        int hi=hexval((unsigned char)h->s[i*2]), lo=hexval((unsigned char)h->s[i*2+1]);
        if(hi<0||lo<0) luc_error("buffer.writehex: invalid hex digit");
        b->b[off+i]=(unsigned char)((hi<<4)|lo);
    }
    RET(0,mknum((double)n)); return 1;
}
LFN(f_buf_readhex){ UNUSED_SELF;
    Buffer *b=checkbuf(L,base,nargs,0,"readhex");
    int off=checkint(L,base,nargs,1,"readhex");
    int n=nargs>=3?checkint(L,base,nargs,2,"readhex"):b->len-off;
    bufrange(b,off,n);
    char *o=(char*)lmalloc((size_t)n*2+1);
    for(int i=0;i<n;i++){
        unsigned char c=b->b[off+i];
        o[i*2]=HEXD[c>>4]; o[i*2+1]=HEXD[c&15];
    }
    RET(0,strv(o,n*2)); free(o); return 1;
}

void lucL_open_buffer(void){
    Table *bf=newlib("buffer"); V.bufferlib=bf;
    reg(bf,"create",f_buf_create); reg(bf,"len",f_buf_len);
    reg(bf,"fill",f_buf_fill);     reg(bf,"copy",f_buf_copy);
    reg(bf,"fromstring",f_buf_fromstring); reg(bf,"tostring",f_buf_tostring);
    reg(bf,"readu8",f_buf_readu8);   reg(bf,"writeu8",f_buf_writeu8);
    reg(bf,"readi8",f_buf_readi8);   reg(bf,"writei8",f_buf_writei8);
    reg(bf,"readu16",f_buf_readu16); reg(bf,"writeu16",f_buf_writeu16);
    reg(bf,"readi16",f_buf_readi16); reg(bf,"writei16",f_buf_writei16);
    reg(bf,"readu32",f_buf_readu32); reg(bf,"writeu32",f_buf_writeu32);
    reg(bf,"readi32",f_buf_readi32); reg(bf,"writei32",f_buf_writei32);
    reg(bf,"readf32",f_buf_readf32); reg(bf,"writef32",f_buf_writef32);
    reg(bf,"readf64",f_buf_readf64); reg(bf,"writef64",f_buf_writef64);
    reg(bf,"readstring",f_buf_readstring); reg(bf,"writestring",f_buf_writestring);
    reg(bf,"readhex",f_buf_readhex);       reg(bf,"writehex",f_buf_writehex);
}


/* luc_lib_coro.c */
/* coro + task lib */
/* coroutine */
LFN(f_co_create){ UNUSED_SELF;
    Value f=AR(0);
    if(f.t!=LT_FUNC&&f.t!=LT_CFUNC)
        luc_error("bad argument #1 to 'create' (function expected, got %s)",type_name(f));
    LucState *co=state_new(64);
    co->stack[0]=f;
    co->cursource=L->cursource;
    RET(0,mkobj(LT_CORO,co)); return 1;
}
LFN(f_co_yield){ UNUSED_SELF;
    if(!g_yp || g_yp->co!=L) luc_error("attempt to yield from outside a coroutine");
    L->yieldbase=base; L->nyield=nargs;
    L->status=CO_SUSPENDED;
    longjmp(g_yp->jb,1);
    return 0;                      /* unreachable */
}
LFN(f_co_resume){ UNUSED_SELF;
    Value cv=AR(0);
    if(cv.t!=LT_CORO) luc_error("bad argument #1 to 'resume' (thread expected, got %s)",type_name(cv));
    LucState *co=AS_CO(cv);
    Value args[32]; int na=nargs-1; if(na<0) na=0; if(na>32) na=32;
    for(int i=0;i<na;i++) args[i]=L->stack[base+1+i];
    Value res[32]; int nres=0;
    if(co_resume(co,args,na,res,&nres)){ RET(0,mkbool(0)); RET(1,V.errval); return 2; }
    RET(0,mkbool(1));
    for(int i=0;i<nres;i++) RET(1+i,res[i]);
    return nres+1;
}
LFN(f_co_wrapped){
    LucState *co=AS_CO(self->up[0]);
    Value args[32]; int na=nargs>32?32:nargs;
    for(int i=0;i<na;i++) args[i]=L->stack[base+i];
    Value res[32]; int nres=0;
    if(co_resume(co,args,na,res,&nres)) luc_throw(V.errval);
    for(int i=0;i<nres;i++) RET(i,res[i]);
    return nres;
}
LFN(f_co_wrap){ UNUSED_SELF;
    Value f=AR(0);
    if(f.t!=LT_FUNC&&f.t!=LT_CFUNC) luc_error("bad argument #1 to 'wrap' (function expected)");
    LucState *co=state_new(64);
    co->stack[0]=f; co->cursource=L->cursource;
    CFunc *c=cfunc_new(f_co_wrapped,"wrapped",1);
    c->up[0]=mkobj(LT_CORO,co);
    RET(0,mkobj(LT_CFUNC,c)); return 1;
}
LFN(f_co_status){ UNUSED_SELF;
    Value cv=AR(0);
    if(cv.t!=LT_CORO) luc_error("bad argument #1 to 'status' (thread expected)");
    LucState *co=AS_CO(cv);
    const char *s = co==V.cur? "running" :
                    (co->status==CO_DEAD? "dead" :
                    (co->status==CO_NORMAL? "normal" : "suspended"));
    RET(0,cstrv(s)); return 1;
}
LFN(f_co_running){ UNUSED_SELF; (void)nargs;
    RET(0,mkobj(LT_CORO,V.cur));
    RET(1,mkbool(V.cur==V.mainco));
    return 2;
}
LFN(f_co_isyieldable){ UNUSED_SELF; (void)nargs;
    RET(0,mkbool(g_yp && g_yp->co==L)); return 1;
}

/* task */
/* trampoline: up[0]=fn, up[1..]=args */
LFN(f_task_trampoline){
    int n=self->nup-1;
    ensure_stack(L,base+n+8);
    L->stack[base]=self->up[0];
    for(int i=0;i<n;i++) L->stack[base+1+i]=self->up[1+i];
    return vm_call(L,base,n,-1);
}
static LucState *make_task(LucState *L,int base,int nargs,int firstarg){
    Value f=L->stack[base+firstarg];
    if(f.t!=LT_FUNC&&f.t!=LT_CFUNC)
        luc_error("bad argument #%d to 'task' (function expected, got %s)",
                  firstarg+1,type_name(f));
    int na=nargs-firstarg-1; if(na<0) na=0;
    CFunc *tr=cfunc_new(f_task_trampoline,"task",na+1);
    tr->up[0]=f;
    for(int i=0;i<na;i++) tr->up[1+i]=L->stack[base+firstarg+1+i];
    LucState *co=state_new(64);
    co->stack[0]=mkobj(LT_CFUNC,tr);
    co->cursource=L->cursource;
    return co;
}
LFN(f_task_wait){ UNUSED_SELF;
    double n = nargs>=1? checknum(L,base,nargs,0,"wait") : 0;
    if(n<0) n=0;
    if(!g_yp || g_yp->co!=L){
        /* main thread: slice-sleep + pump tasks (servers need this) */
        double t0=luc_now(), end=t0+n;
        for(;;){
            sched_poll();
            double now=luc_now();
            if(now>=end) break;
            double left=end-now;
            luc_sleep(left<0.01?left:0.01);
        }
        RET(0,mknum(luc_now()-t0)); return 1;
    }
    L->waketime=n;
    sched_add(L,luc_now()+n);
    L->yieldbase=base; L->nyield=0;
    L->status=CO_SUSPENDED;
    longjmp(g_yp->jb,1);
    return 0;
}
LFN(f_task_spawn){ UNUSED_SELF;
    LucState *co=make_task(L,base,nargs,0);
    Value cv=mkobj(LT_CORO,co);
    RET(0,cv);                                  /* root before resume */
    Value res[32]; int nres=0;
    if(co_resume(co,NULL,0,res,&nres)){
        Str *s=tostr(V.errval);
        luc_report_error(s->s,"this happened inside task.spawn; the rest of the program kept running");
    }
    RET(0,cv); return 1;
}
LFN(f_task_defer){ UNUSED_SELF;
    LucState *co=make_task(L,base,nargs,0);
    Value cv=mkobj(LT_CORO,co);
    RET(0,cv);
    co->waketime=0;
    sched_add(co,luc_now());
    RET(0,cv); return 1;
}
LFN(f_task_delay){ UNUSED_SELF;
    double d=checknum(L,base,nargs,0,"delay");
    if(d<0) d=0;
    LucState *co=make_task(L,base,nargs,1);
    Value cv=mkobj(LT_CORO,co);
    RET(0,cv);
    co->waketime=d;
    sched_add(co,luc_now()+d);
    RET(0,cv); return 1;
}
LFN(f_task_cancel){ UNUSED_SELF;
    Value cv=AR(0);
    if(cv.t!=LT_CORO) luc_error("bad argument #1 to 'cancel' (thread expected)");
    LucState *co=AS_CO(cv);
    if(co==V.cur) luc_error("cannot cancel the running thread");
    co->status=CO_DEAD;
    for(int i=0;i<V.nsched;i++) if(V.sched[i].co==co){ sched_remove(i); break; }
    return 0;
}

void lucL_open_coro(void){
    Table *c=newlib("coroutine");
    reg(c,"create",f_co_create); reg(c,"resume",f_co_resume);
    reg(c,"yield",f_co_yield);   reg(c,"status",f_co_status);
    reg(c,"wrap",f_co_wrap);     reg(c,"running",f_co_running);
    reg(c,"isyieldable",f_co_isyieldable);
/* task */
    Table *tk=newlib("task");
    reg(tk,"wait",f_task_wait);   reg(tk,"spawn",f_task_spawn);
    reg(tk,"delay",f_task_delay); reg(tk,"defer",f_task_defer);
    reg(tk,"cancel",f_task_cancel);
}


/* luc_lib_io.c */
/* io lib + file methods */
/* io */
static FileH *checkfile(LucState *L,int base,int nargs,int i,const char *fn){
    Value v=AR(i);
    if(v.t!=LT_FILE) luc_error("bad argument #%d to '%s' (file expected, got %s)",
                               i+1,fn,type_name(v));
    FileH *h=AS_FILE(v);
    if(h->closed || !h->f) luc_error("attempt to use a closed file");
    return h;
}
static Str *read_line_str(FILE *f,int keepnl){
    size_t cap=128,len=0; char *b=(char*)lmalloc(cap); int c=EOF;
    while((c=fgetc(f))!=EOF){
        if(len+2>cap){ cap*=2; b=(char*)lrealloc(b,cap); }
        if(c=='\n'){ if(keepnl) b[len++]=(char)c; break; }
        b[len++]=(char)c;
    }
    if(c==EOF && len==0){ free(b); return NULL; }
    Str *s=str_new(b,(int)len); free(b); return s;
}
static Str *read_all_str(FILE *f){
    size_t cap=1024,len=0; char *b=(char*)lmalloc(cap); size_t n;
    for(;;){
        if(len+512>cap){ cap*=2; b=(char*)lrealloc(b,cap); }
        n=fread(b+len,1,cap-len,f);
        len+=n;
        if(n==0) break;
    }
    Str *s=str_new(b,(int)len); free(b); return s;
}
static Str *read_count_str(FILE *f,int count){
    if(count<=0){ int c=fgetc(f); if(c==EOF) return NULL; ungetc(c,f); return str_new("",0); }
    char *b=(char*)lmalloc((size_t)count+1);
    size_t n=fread(b,1,(size_t)count,f);
    if(n==0){ free(b); return NULL; }
    Str *s=str_new(b,(int)n); free(b); return s;
}
/* read by formats from arg `first` */
static int io_read_aux(LucState *L,int base,int nargs,FILE *f,int first){
    int out=0;
    if(first>=nargs){
        Str *s=read_line_str(f,0);
        if(s) RET(0,mkobj(LT_STR,s)); else RET(0,NIL);
        return 1;
    }
    for(int i=first;i<nargs;i++){
        Value fmt=AR(i);
        if(fmt.t==LT_NUM){
            Str *s=read_count_str(f,(int)fmt.u.n);
            if(s) RET(out,mkobj(LT_STR,s)); else RET(out,NIL);
            out++; continue;
        }
        Str *fs=checkstr(L,base,nargs,i,"read");
        const char *p=fs->s;
        if(*p=='*') p++;
        switch(*p){
            case 'l': case 'L': {
                Str *s=read_line_str(f,*p=='L');
                if(s) RET(out,mkobj(LT_STR,s)); else RET(out,NIL);
                break; }
            case 'a': RET(out,mkobj(LT_STR,read_all_str(f))); break;
            case 'n': {
                double d;
                if(fscanf(f,"%lf",&d)==1) RET(out,mknum(d)); else RET(out,NIL);
                break; }
            default: luc_error("bad argument #%d to 'read' (invalid format)",i+1);
        }
        out++;
    }
    return out;
}
LFN(f_io_write){ UNUSED_SELF;
    for(int i=0;i<nargs;i++){
        Value v=L->stack[base+i];
        if(v.t!=LT_STR && v.t!=LT_NUM)
            luc_error("bad argument #%d to 'write' (string expected, got %s)",i+1,type_name(v));
        Str *s=tostr(v);
        fwrite(s->s,1,(size_t)s->len,stdout);
    }
    fflush(stdout);              /* flush for progress lines */
    return 0;
}
LFN(f_io_replace){ UNUSED_SELF;
    fputs("\r\033[2K",stdout);    /* home + erase line */
    for(int i=0;i<nargs;i++){
        Value v=L->stack[base+i];
        if(v.t!=LT_STR && v.t!=LT_NUM)
            luc_error("bad argument #%d to 'replace' (string expected, got %s)",i+1,type_name(v));
        Str *s=tostr(v);
        fwrite(s->s,1,(size_t)s->len,stdout);
    }
    fflush(stdout);
    return 0;
}
LFN(f_io_clearline){ UNUSED_SELF; (void)L; (void)base; (void)nargs;
    fputs("\r\033[2K",stdout);
    fflush(stdout);
    return 0;
}
LFN(f_io_eraseline){ UNUSED_SELF; (void)L; (void)base; (void)nargs;
    fputs("\033[1A\r\033[2K",stdout); /* up+home+erase */
    fflush(stdout);
    return 0;
}
LFN(f_io_clear){ UNUSED_SELF; (void)L; (void)base; (void)nargs;
    fputs("\033[2J\033[H",stdout); /* clear screen+home */
    fflush(stdout);
    return 0;
}
LFN(f_io_read){ UNUSED_SELF; return io_read_aux(L,base,nargs,stdin,0); }
LFN(f_io_open){ UNUSED_SELF;
    Str *path=checkstr(L,base,nargs,0,"open");
    const char *mode = nargs>=2? checkstr(L,base,nargs,1,"open")->s : "r";
    FILE *f=fopen(path->s,mode);
    if(!f){ RET(0,NIL); RET(1,cstrv("cannot open file")); RET(2,mknum(2)); return 3; }
    RET(0,mkobj(LT_FILE,file_new(f,0)));
    return 1;
}
LFN(f_io_close){ UNUSED_SELF;
    if(nargs==0){ return 0; }
    FileH *h=checkfile(L,base,nargs,0,"close");
    if(!h->isstd) fclose(h->f);
    h->closed=1; h->f=NULL;
    RET(0,mkbool(1)); return 1;
}
LFN(f_file_write){ UNUSED_SELF;
    FileH *h=checkfile(L,base,nargs,0,"write");
    for(int i=1;i<nargs;i++){
        Str *s=tostr(L->stack[base+i]);
        fwrite(s->s,1,(size_t)s->len,h->f);
    }
    RET(0,AR(0)); return 1;
}
LFN(f_file_read){ UNUSED_SELF;
    FileH *h=checkfile(L,base,nargs,0,"read");
    return io_read_aux(L,base,nargs,h->f,1);
}
LFN(f_file_flush){ UNUSED_SELF;
    FileH *h=checkfile(L,base,nargs,0,"flush"); fflush(h->f); RET(0,AR(0)); return 1;
}
LFN(f_file_seek){ UNUSED_SELF;
    FileH *h=checkfile(L,base,nargs,0,"seek");
    const char *wh = nargs>=2? checkstr(L,base,nargs,1,"seek")->s : "cur";
    long off = nargs>=3? (long)checknum(L,base,nargs,2,"seek") : 0;
    int w = strcmp(wh,"set")==0?SEEK_SET : (strcmp(wh,"end")==0?SEEK_END:SEEK_CUR);
    if(fseek(h->f,off,w)!=0){ RET(0,NIL); RET(1,cstrv("seek failed")); return 2; }
    RET(0,mknum((double)ftell(h->f))); return 1;
}
LFN(f_lines_iter){
    Value fv=self->up[0];
    FileH *h=AS_FILE(fv);
    if(h->closed||!h->f){ RET(0,NIL); return 1; }
    Str *s=read_line_str(h->f,0);
    if(!s){
        if(!h->isstd && (int)self->up[1].u.n){ fclose(h->f); h->f=NULL; h->closed=1; }
        RET(0,NIL); return 1;
    }
    RET(0,mkobj(LT_STR,s)); return 1;
}
LFN(f_io_lines){ UNUSED_SELF;
    FileH *h; int autoclose=0;
    if(nargs==0 || AR(0).t==LT_NIL){ h=file_new(stdin,1); }
    else {
        Str *p=checkstr(L,base,nargs,0,"lines");
        FILE *f=fopen(p->s,"r");
        if(!f) luc_error("cannot open '%s'",p->s);
        h=file_new(f,0); autoclose=1;
    }
    CFunc *c=cfunc_new(f_lines_iter,"lines",2);
    c->up[0]=mkobj(LT_FILE,h);
    c->up[1]=mknum(autoclose);
    RET(0,mkobj(LT_CFUNC,c));
    return 1;
}
LFN(f_file_lines){ UNUSED_SELF;
    FileH *h=checkfile(L,base,nargs,0,"lines");
    CFunc *c=cfunc_new(f_lines_iter,"lines",2);
    c->up[0]=AR(0); c->up[1]=mknum(0); (void)h;
    RET(0,mkobj(LT_CFUNC,c));
    return 1;
}
LFN(f_io_popen){ UNUSED_SELF;
    Str *cmd=checkstr(L,base,nargs,0,"popen");
    const char *mode=nargs>=2?checkstr(L,base,nargs,1,"popen")->s:"r";
#if defined(_WIN32)
    FILE *fp=_popen(cmd->s,mode);
#else
    FILE *fp=popen(cmd->s,mode);
#endif
    if(!fp){ RET(0,NIL); RET(1,cstrv("cannot start process")); return 2; }
    FileH *h=file_new(fp,0);
    h->ispipe=1;
    RET(0,mkobj(LT_FILE,h)); return 1;
}

/* 15. library registration */

void lucL_open_io(void){
    Table *io=newlib("io");
    reg(io,"write",f_io_write); reg(io,"read",f_io_read);
    reg(io,"replace",f_io_replace); reg(io,"clearline",f_io_clearline);
    reg(io,"eraseline",f_io_eraseline); reg(io,"clear",f_io_clear);
    reg(io,"open",f_io_open);   reg(io,"close",f_io_close);
    reg(io,"lines",f_io_lines);
    reg(io,"popen",f_io_popen);
    V.filelib=tab_new(0);
    reg(V.filelib,"read",f_file_read);   reg(V.filelib,"write",f_file_write);
    reg(V.filelib,"close",f_io_close);   reg(V.filelib,"lines",f_file_lines);
    reg(V.filelib,"seek",f_file_seek);   reg(V.filelib,"flush",f_file_flush);
    tab_set(io,cstrv("stdout"),mkobj(LT_FILE,file_new(stdout,1)));
    tab_set(io,cstrv("stderr"),mkobj(LT_FILE,file_new(stderr,1)));
    tab_set(io,cstrv("stdin"), mkobj(LT_FILE,file_new(stdin ,1)));
}


/* luc_lib_json.c */
/* aikern: native kernels for lanternl (luc_modules/matrix.luc). Matrices there are tables with
   the row-major data in keys 1..rows*cols (the table's array part). Each kernel copies its
   inputs to plain doubles, computes, and writes back, keeping the exact accumulation order of
   the Lua loops it replaces so results are bit-for-bit identical. */
static double *aik_read(Table *t,int n,const char *fn,const char *what){
    double *v;
    size_t cnt;
    if(n<0) luc_error("aikern.%s: bad size",fn);
    cnt= n>0? (size_t)n : 1;              /* n<0 never gets here; keeps gcc's size check quiet */
    v=(double*)malloc(sizeof(double)*cnt);
    if(!v) luc_error("aikern.%s: out of memory",fn);
    for(int i=0;i<n;i++){
        Value x= i<t->alen? t->arr[i] : tab_get(t,mknum((double)(i+1)));
        if(x.t!=LT_NUM){ free(v); luc_error("aikern.%s: %s[%d] is not a number (got %s)",fn,what,i+1,type_name(x)); }
        v[i]=x.u.n;
    }
    return v;
}
static void aik_write(Table *t,const double *v,int n){
    if(t->alen>=n){ for(int i=0;i<n;i++) t->arr[i]=mknum(v[i]); return; }
    for(int i=0;i<n;i++) tab_set(t,mknum((double)(i+1)),mknum(v[i]));
}
static int aik_dims(LucState *L,int base,int nargs,const char *fn,Table **a,Table **b,Table **r,int *m,int *k,int *n){
    *a=checktab(L,base,nargs,0,fn); *b=checktab(L,base,nargs,1,fn); *r=checktab(L,base,nargs,2,fn);
    *m=checkint(L,base,nargs,3,fn); *k=checkint(L,base,nargs,4,fn); *n=checkint(L,base,nargs,5,fn);
    if(*m<0||*k<0||*n<0) luc_error("aikern.%s: negative size",fn);
    if((double)*m*(double)*k>2e9||(double)*k*(double)*n>2e9||(double)*m*(double)*n>2e9) luc_error("aikern.%s: matrix too large",fn);
    return truthy(AR(6));
}
/* r(m x n) = a(m x k) * b(k x n)   [r += ... when acc] */
LFN(f_aik_mm){ UNUSED_SELF;
    Table *ta,*tb,*tr; int m,k,n, acc=aik_dims(L,base,nargs,"mm",&ta,&tb,&tr,&m,&k,&n);
    double *a=aik_read(ta,m*k,"mm","a"), *b=aik_read(tb,k*n,"mm","b"), *r;
    r= acc? aik_read(tr,m*n,"mm","out") : (double*)calloc((size_t)(m*n?m*n:1),sizeof(double));
    if(!r){ free(a); free(b); luc_error("aikern.mm: out of memory"); }
    for(int i=0;i<m;i++){
        const double *ar=a+(size_t)i*k; double *rr=r+(size_t)i*n; int p0=0;
        if(!acc && k>0){
            double av=ar[0];
            if(av!=0) for(int j=0;j<n;j++) rr[j]=av*b[j];
            else for(int j=0;j<n;j++) rr[j]=0;
            p0=1;
        }
        for(int p=p0;p<k;p++){
            double av=ar[p];
            if(av!=0){ const double *br=b+(size_t)p*n; for(int j=0;j<n;j++) rr[j]=rr[j]+av*br[j]; }
        }
    }
    aik_write(tr,r,m*n);
    free(a); free(b); free(r);
    return 0;
}
/* r(m x n) = a(m x k) * b(n x k)^T */
LFN(f_aik_mm_nt){ UNUSED_SELF;
    Table *ta,*tb,*tr; int m,k,n, acc=aik_dims(L,base,nargs,"mm_nt",&ta,&tb,&tr,&m,&k,&n);
    double *a=aik_read(ta,m*k,"mm_nt","a"), *b=aik_read(tb,n*k,"mm_nt","b"), *r;
    r= acc? aik_read(tr,m*n,"mm_nt","out") : (double*)calloc((size_t)(m*n?m*n:1),sizeof(double));
    if(!r){ free(a); free(b); luc_error("aikern.mm_nt: out of memory"); }
    for(int i=0;i<m;i++){
        const double *ar=a+(size_t)i*k;
        for(int j=0;j<n;j++){
            const double *br=b+(size_t)j*k; double s=0;
            for(int p=0;p<k;p++) s=s+ar[p]*br[p];
            if(acc) r[(size_t)i*n+j]=r[(size_t)i*n+j]+s; else r[(size_t)i*n+j]=s;
        }
    }
    aik_write(tr,r,m*n);
    free(a); free(b); free(r);
    return 0;
}
/* r(k x n) = a(m x k)^T * b(m x n) */
LFN(f_aik_mm_tn){ UNUSED_SELF;
    Table *ta,*tb,*tr; int m,k,n, acc=aik_dims(L,base,nargs,"mm_tn",&ta,&tb,&tr,&m,&k,&n);
    double *a=aik_read(ta,m*k,"mm_tn","a"), *b=aik_read(tb,m*n,"mm_tn","b"), *r;
    r= acc? aik_read(tr,k*n,"mm_tn","out") : (double*)calloc((size_t)(k*n?k*n:1),sizeof(double));
    if(!r){ free(a); free(b); luc_error("aikern.mm_tn: out of memory"); }
    for(int i=0;i<m;i++){
        const double *ar=a+(size_t)i*k, *br=b+(size_t)i*n;
        for(int p=0;p<k;p++){
            double av=ar[p];
            if(av!=0){ double *rr=r+(size_t)p*n; for(int j=0;j<n;j++) rr[j]=rr[j]+av*br[j]; }
        }
    }
    aik_write(tr,r,k*n);
    free(a); free(b); free(r);
    return 0;
}
static Value lucL_aikern_module(void){
    Table *t=tab_new(0);
    reg(t,"mm",f_aik_mm);
    reg(t,"mm_nt",f_aik_mm_nt);
    reg(t,"mm_tn",f_aik_mm_tn);
    tab_set(t,cstrv("version"),mknum(1));
    return mkobj(LT_TABLE,t);
}

/* JSON module (require "json") */
/* JSON */
typedef struct { char *b; size_t len,cap; } SBuf;
static void sb_init(SBuf *s){ s->cap=256; s->len=0; s->b=(char*)lmalloc(s->cap); }
static void sb_put(SBuf *s,const char *p,size_t n){
    if(s->len+n+1>s->cap){ while(s->len+n+1>s->cap) s->cap*=2;
                           s->b=(char*)lrealloc(s->b,s->cap); }
    memcpy(s->b+s->len,p,n); s->len+=n; s->b[s->len]=0;
}
static void sb_puts(SBuf *s,const char *p){ sb_put(s,p,strlen(p)); }
static void sb_putc(SBuf *s,char c){ sb_put(s,&c,1); }

static void json_str(SBuf *o,Str *s){
    sb_putc(o,'"');
    for(int i=0;i<s->len;i++){
        unsigned char c=(unsigned char)s->s[i];
        switch(c){
            case '"':  sb_puts(o,"\\\""); break;
            case '\\': sb_puts(o,"\\\\"); break;
            case '\n': sb_puts(o,"\\n"); break;
            case '\r': sb_puts(o,"\\r"); break;
            case '\t': sb_puts(o,"\\t"); break;
            case '\b': sb_puts(o,"\\b"); break;
            case '\f': sb_puts(o,"\\f"); break;
            default:
                if(c<0x20){ char u[8]; snprintf(u,sizeof u,"\\u%04x",c); sb_puts(o,u); }
                else sb_putc(o,(char)c);
        }
    }
    sb_putc(o,'"');
}
static void json_indent(SBuf *o,int pretty,int depth){
    if(!pretty) return;
    sb_putc(o,'\n');
    for(int i=0;i<depth;i++) sb_puts(o,"  ");
}
static int table_is_seq(Table *t){ return t->alen>0 && t->ecount==0; }

static void json_encode_val(Value v,SBuf *o,int pretty,int depth){
    char nb[64];
    if(depth>100) luc_error("json.encode: nested too deeply");
    switch(v.t){
        case LT_NIL:  sb_puts(o,"null"); return;
        case LT_BOOL: sb_puts(o,v.u.b?"true":"false"); return;
        case LT_NUM:
            if(v.u.n!=v.u.n||v.u.n==HUGE_VAL||v.u.n==-HUGE_VAL)
                luc_error("json.encode: cannot encode nan/inf");
            num2str(v.u.n,nb,sizeof nb); sb_puts(o,nb); return;
        case LT_STR: json_str(o,AS_STR(v)); return;
        case LT_LIST: case LT_TABLE: break;
        default: luc_error("json.encode: cannot encode %s",type_name(v));
    }
    Table *t=AS_TAB(v);
    if(v.t==LT_LIST || table_is_seq(t)){
        int n=(v.t==LT_LIST)?t->alen:tab_len(t);
        if(n==0){ sb_puts(o,"[]"); return; }
        sb_putc(o,'[');
        for(int i=1;i<=n;i++){
            if(i>1) sb_putc(o,',');
            json_indent(o,pretty,depth+1);
            json_encode_val(tab_get(t,mknum((double)i)),o,pretty,depth+1);
        }
        json_indent(o,pretty,depth); sb_putc(o,']');
        return;
    }
    int cap=16,n=0; Str **keys=(Str**)lmalloc(sizeof(Str*)*(size_t)cap);
    Value k=NIL,val;
    while(tab_next(t,k,&k,&val)){
        if(k.t!=LT_STR && k.t!=LT_NUM) continue;
        if(n==cap){ cap*=2; keys=(Str**)lrealloc(keys,sizeof(Str*)*(size_t)cap); }
        keys[n++]=tostr(k);
    }
    for(int i=1;i<n;i++){
        Str *key=keys[i]; int j=i-1;
        while(j>=0 && strcmp(keys[j]->s,key->s)>0){ keys[j+1]=keys[j]; j--; }
        keys[j+1]=key;
    }
    if(n==0){ free(keys); sb_puts(o,"{}"); return; }
    sb_putc(o,'{');
    for(int i=0;i<n;i++){
        if(i) sb_putc(o,',');
        json_indent(o,pretty,depth+1);
        json_str(o,keys[i]);
        sb_putc(o,':'); if(pretty) sb_putc(o,' ');
        json_encode_val(tab_get(t,mkobj(LT_STR,keys[i])),o,pretty,depth+1);
    }
    json_indent(o,pretty,depth); sb_putc(o,'}');
    free(keys);
}

LFN(f_json_encode){ UNUSED_SELF;
    int pretty=nargs>=2 && truthy(AR(1));
    SBuf o; sb_init(&o);
    json_encode_val(AR(0),&o,pretty,0);
    RET(0,strv(o.b,(int)o.len));
    free(o.b);
    return 1;
}

typedef struct { const char *p,*end; int depth; } JParse;
static Value json_parse(JParse *j);

/* exactly four hex digits -> *out; 0 when missing/bad */
static int json_hex4(JParse *j,unsigned *out){
    unsigned cp=0;
    if(j->end-j->p<4) return 0;
    for(int i=0;i<4;i++){
        int h=hexval((unsigned char)*j->p++);
        if(h<0) return 0;
        cp=cp*16+(unsigned)h;
    }
    *out=cp; return 1;
}
static void json_put_utf8(SBuf *o,unsigned cp){
    if(cp<0x80) sb_putc(o,(char)cp);
    else if(cp<0x800){ sb_putc(o,(char)(0xC0|(cp>>6))); sb_putc(o,(char)(0x80|(cp&0x3F))); }
    else if(cp<0x10000){ sb_putc(o,(char)(0xE0|(cp>>12))); sb_putc(o,(char)(0x80|((cp>>6)&0x3F))); sb_putc(o,(char)(0x80|(cp&0x3F))); }
    else { sb_putc(o,(char)(0xF0|(cp>>18))); sb_putc(o,(char)(0x80|((cp>>12)&0x3F)));
           sb_putc(o,(char)(0x80|((cp>>6)&0x3F))); sb_putc(o,(char)(0x80|(cp&0x3F))); }
}
static Value json_parse_string(JParse *j){
    j->p++;
    SBuf o; sb_init(&o);
    while(j->p<j->end && *j->p!='"'){
        if(*j->p=='\\'){
            j->p++;
            if(j->p>=j->end) break;
            char c=*j->p++;
            switch(c){
                case 'n': sb_putc(&o,'\n'); break; case 't': sb_putc(&o,'\t'); break;
                case 'r': sb_putc(&o,'\r'); break; case 'b': sb_putc(&o,'\b'); break;
                case 'f': sb_putc(&o,'\f'); break; case '/': sb_putc(&o,'/');   break;
                case '"': sb_putc(&o,'"');   break; case '\\':sb_putc(&o,'\\'); break;
                case 'u': {
                    unsigned cp;
                    if(!json_hex4(j,&cp)){ free(o.b); luc_error("json.decode: bad \\u escape"); }
                    if(cp>=0xD800 && cp<=0xDBFF){
                        /* UTF-16 surrogate pair: \uD83D\uDE00 -> one 4-byte UTF-8 char */
                        unsigned lo;
                        if(j->end-j->p>=6 && j->p[0]=='\\' && j->p[1]=='u'){
                            const char *save=j->p;
                            j->p+=2;
                            if(json_hex4(j,&lo) && lo>=0xDC00 && lo<=0xDFFF)
                                cp=0x10000+((cp-0xD800)<<10)+(lo-0xDC00);
                            else { j->p=save; cp=0xFFFD; }
                        } else cp=0xFFFD;
                    } else if(cp>=0xDC00 && cp<=0xDFFF) cp=0xFFFD;   /* lone low surrogate */
                    json_put_utf8(&o,cp);
                    break; }
                default: free(o.b); luc_error("json.decode: bad escape");
            }
        } else sb_putc(&o,*j->p++);
    }
    if(j->p>=j->end){ free(o.b); luc_error("json.decode: unterminated string"); }
    j->p++;
    Value v=strv(o.b,(int)o.len); free(o.b);
    return v;
}

static void jskip(JParse *j){
    while(j->p<j->end && (*j->p==' '||*j->p=='\t'||*j->p=='\n'||*j->p=='\r')) j->p++;
}

static Value json_parse(JParse *j){
    jskip(j);
    if(j->p>=j->end) luc_error("json.decode: unexpected end");
    if(j->depth++>200) luc_error("json.decode: nested too deeply");
    Value out=NIL;
    char c=*j->p;
    if(c=='{'){
        Table *t=tab_new(0); out=mkobj(LT_TABLE,t);
        j->p++; jskip(j);
        if(j->p<j->end && *j->p=='}'){ j->p++; j->depth--; return out; }
        for(;;){
            jskip(j);
            if(j->p>=j->end||*j->p!='"') luc_error("json.decode: expected key");
            Value k=json_parse_string(j);
            jskip(j);
            if(j->p>=j->end||*j->p!=':') luc_error("json.decode: expected ':'");
            j->p++;
            Value v=json_parse(j);
            if(v.t!=LT_NIL) tab_set(t,k,v);
            jskip(j);
            if(j->p<j->end&&*j->p==','){ j->p++; continue; }
            if(j->p<j->end&&*j->p=='}'){ j->p++; break; }
            luc_error("json.decode: expected ',' or '}'");
        }
    } else if(c=='['){
        Table *t=tab_new(1); out=mkobj(LT_LIST,t);
        j->p++; jskip(j);
        if(j->p<j->end&&*j->p==']'){ j->p++; j->depth--; return out; }
        for(;;){
            list_push(t,json_parse(j));
            jskip(j);
            if(j->p<j->end&&*j->p==','){ j->p++; continue; }
            if(j->p<j->end&&*j->p==']'){ j->p++; break; }
            luc_error("json.decode: expected ',' or ']'");
        }
    } else if(c=='"'){
        out=json_parse_string(j);
    } else if(!strncmp(j->p,"true",4)&&j->end-j->p>=4){ out=mkbool(1); j->p+=4; }
      else if(!strncmp(j->p,"false",5)&&j->end-j->p>=5){ out=mkbool(0); j->p+=5; }
      else if(!strncmp(j->p,"null",4)&&j->end-j->p>=4){ out=NIL; j->p+=4; }
      else {
        char *endp; double d=strtod(j->p,&endp);
        if(endp==j->p) luc_error("json.decode: unexpected char '%c'",c);
        out=mknum(d); j->p=endp;
    }
    j->depth--;
    return out;
}

LFN(f_json_decode){ UNUSED_SELF;
    Str *s=checkstr(L,base,nargs,0,"decode");
    JParse j; j.p=s->s; j.end=s->s+s->len; j.depth=0;
    Value v=json_parse(&j);
    jskip(&j);
    if(j.p!=j.end) luc_error("json.decode: trailing garbage");
    RET(0,v); return 1;
}

Value lucL_json_module(void){
    Table *t=tab_new(0);
    tab_set(t,cstrv("encode"),mkobj(LT_CFUNC,cfunc_new(f_json_encode,"encode",0)));
    tab_set(t,cstrv("decode"),mkobj(LT_CFUNC,cfunc_new(f_json_decode,"decode",0)));
    return mkobj(LT_TABLE,t);
}


/* luc_lib_list.c */
/* list + table lib (share sort/concat) */
/* list methods */
LFN(f_list_append){ UNUSED_SELF;
    Table *t=checktab(L,base,nargs,0,"append");
    for(int i=1;i<nargs;i++) list_push(t,L->stack[base+i]);
    RET(0,AR(0)); return 1;
}
LFN(f_list_pop){ UNUSED_SELF;
    Table *t=checktab(L,base,nargs,0,"pop");
    int pos = nargs>=2? checkint(L,base,nargs,1,"pop") : t->alen;
    RET(0,list_removeat(t,pos)); return 1;
}
LFN(f_list_insert){ UNUSED_SELF;
    Table *t=checktab(L,base,nargs,0,"insert");
    if(nargs>=3) list_insert(t,checkint(L,base,nargs,1,"insert"),AR(2));
    else list_push(t,AR(1));
    return 0;
}
LFN(f_list_remove){ UNUSED_SELF;
    Table *t=checktab(L,base,nargs,0,"remove");
    int pos = nargs>=2? checkint(L,base,nargs,1,"remove") : t->alen;
    RET(0,list_removeat(t,pos)); return 1;
}
LFN(f_list_len){ UNUSED_SELF;
    Table *t=checktab(L,base,nargs,0,"len");
    RET(0,mknum((double)(t->o.type==LT_LIST? t->alen : tab_len(t)))); return 1;
}
LFN(f_list_contains){ UNUSED_SELF;
    Table *t=checktab(L,base,nargs,0,"contains");
    RET(0,mkbool(vm_in(AR(1),AR(0)))); (void)t; return 1;
}
LFN(f_list_indexof){ UNUSED_SELF;
    Table *t=checktab(L,base,nargs,0,"indexof");
    for(int i=0;i<t->alen;i++)
        if(val_rawequal(t->arr[i],AR(1))){ RET(0,mknum((double)(i+1))); return 1; }
    RET(0,NIL); return 1;
}
LFN(f_list_clear){ UNUSED_SELF;
    Table *t=checktab(L,base,nargs,0,"clear");
    for(int i=0;i<t->alen;i++) t->arr[i]=NIL;
    t->alen=0; return 0;
}
LFN(f_list_extend){ UNUSED_SELF;
    Table *t=checktab(L,base,nargs,0,"extend");
    Table *o=checktab(L,base,nargs,1,"extend");
    int n=o->o.type==LT_LIST?o->alen:tab_len(o);
    for(int i=1;i<=n;i++) list_push(t,tab_get(o,mknum((double)i)));
    RET(0,AR(0)); return 1;
}
LFN(f_list_reverse){ UNUSED_SELF;
    Table *t=checktab(L,base,nargs,0,"reverse");
    for(int i=0,j=t->alen-1;i<j;i++,j--){ Value tmp=t->arr[i]; t->arr[i]=t->arr[j]; t->arr[j]=tmp; }
    return 0;
}
static int sort_less(LucState *L,int scratch,Value cmp,Value a,Value b){
    if(cmp.t==LT_NIL) return vm_lessthan(a,b,0);
    ensure_stack(L,scratch+8);
    L->stack[scratch]=cmp; L->stack[scratch+1]=a; L->stack[scratch+2]=b;
    vm_call(L,scratch,2,1);
    return truthy(L->stack[scratch]);
}
/* Stable merge sort, O(n log n) compares. Works on a private copy that is kept reachable
   (as a list on the stack), so a comparator that resizes the list or allocates is harmless. */
LFN(f_list_sort){ UNUSED_SELF;
    Table *t=checktab(L,base,nargs,0,"sort");
    Value cmp=AR(1);
    int n=t->o.type==LT_LIST? t->alen : tab_len(t);
    if(n>t->alen) n=t->alen;
    if(n<2) return 0;
    if(cmp.t==LT_NIL){                           /* no comparator: check types up front */
        int nums=1, strs=1;
        for(int i=0;i<n;i++){ if(t->arr[i].t!=LT_NUM) nums=0; if(t->arr[i].t!=LT_STR) strs=0; }
        if(!nums && !strs) for(int i=1;i<n;i++) (void)vm_lessthan(t->arr[i],t->arr[0],0);
    }
    int keep=base+nargs+1, scratch=base+nargs+4;
    ensure_stack(L,scratch+16);
    Table *a=tab_new(1), *b=tab_new(1);
    L->stack[keep]=mkobj(LT_LIST,a); L->stack[keep+1]=mkobj(LT_LIST,b);
    if(L->top<keep+2) L->top=keep+2;
    for(int i=0;i<n;i++) list_push(a,t->arr[i]);
    for(int i=0;i<n;i++) list_push(b,NIL);
    Value *src=a->arr, *dst=b->arr;
    /* bottom-up: runs of 1, insertion-sorted to width 8 first (fewer passes) */
    for(int lo=0;lo<n;lo+=8){
        int hi=lo+8<n?lo+8:n;
        for(int i=lo+1;i<hi;i++){
            Value key=src[i]; int j=i-1;
            L->stack[scratch+8]=key;              /* key stays reachable during callbacks */
            while(j>=lo && sort_less(L,scratch,cmp,key,src[j])){ src[j+1]=src[j]; j--; }
            src[j+1]=key;
        }
    }
    for(int w=8;w<n;w*=2){
        for(int lo=0;lo<n;lo+=2*w){
            int mid=lo+w<n?lo+w:n, hi=lo+2*w<n?lo+2*w:n, i=lo, j=mid, k=lo;
            while(i<mid && j<hi){
                if(sort_less(L,scratch,cmp,src[j],src[i])) dst[k++]=src[j++];
                else dst[k++]=src[i++];
            }
            while(i<mid) dst[k++]=src[i++];
            while(j<hi) dst[k++]=src[j++];
        }
        Value *tmp=src; src=dst; dst=tmp;
    }
    /* write back (the comparator may have changed the list's length) */
    {
        int m=n<t->alen?n:t->alen;
        for(int i=0;i<m;i++) t->arr[i]=src[i];
    }
    L->stack[keep]=NIL; L->stack[keep+1]=NIL;
    return 0;
}
LFN(f_list_tostring){ UNUSED_SELF;
    RET(0,mkobj(LT_STR,tostr(AR(0)))); return 1;
}

/* table */
LFN(f_tbl_insert){ UNUSED_SELF;
    Table *t=checktab(L,base,nargs,0,"insert");
    if(nargs>=3){
        int pos=checkint(L,base,nargs,1,"insert");
        int n=t->o.type==LT_LIST?t->alen:tab_len(t);
        if(t->o.type==LT_LIST) list_insert(t,pos,AR(2));
        else {
            for(int i=n;i>=pos;i--) tab_set(t,mknum((double)(i+1)),tab_get(t,mknum((double)i)));
            tab_set(t,mknum((double)pos),AR(2));
        }
    } else {
        int n=t->o.type==LT_LIST?t->alen:tab_len(t);
        tab_set(t,mknum((double)(n+1)),AR(1));
    }
    return 0;
}
LFN(f_tbl_remove){ UNUSED_SELF;
    Table *t=checktab(L,base,nargs,0,"remove");
    int n=t->o.type==LT_LIST?t->alen:tab_len(t);
    int pos = nargs>=2? checkint(L,base,nargs,1,"remove") : n;
    if(n==0){ RET(0,NIL); return 1; }
    if(t->o.type==LT_LIST){ RET(0,list_removeat(t,pos)); return 1; }
    Value v=tab_get(t,mknum((double)pos));
    for(int i=pos;i<n;i++) tab_set(t,mknum((double)i),tab_get(t,mknum((double)(i+1))));
    tab_set(t,mknum((double)n),NIL);
    RET(0,v); return 1;
}
LFN(f_tbl_concat){ UNUSED_SELF;
    Table *t=checktab(L,base,nargs,0,"concat");
    Str *sep = nargs>=2 && AR(1).t!=LT_NIL? checkstr(L,base,nargs,1,"concat") : NULL;
    int n=t->o.type==LT_LIST?t->alen:tab_len(t);
    int i = nargs>=3? checkint(L,base,nargs,2,"concat") : 1;
    int j = nargs>=4? checkint(L,base,nargs,3,"concat") : n;
    size_t cap=64,len=0; char *b=(char*)lmalloc(cap);
    for(int x=i;x<=j;x++){
        Value v=tab_get(t,mknum((double)x));
        if(v.t!=LT_STR&&v.t!=LT_NUM) luc_error("invalid value (at index %d) in table.concat",x);
        Str *s=tostr(v);
        size_t need=len+(size_t)s->len+(sep?(size_t)sep->len:0)+1;
        if(need>cap){ while(need>cap) cap*=2; b=(char*)lrealloc(b,cap); }
        memcpy(b+len,s->s,(size_t)s->len); len+=(size_t)s->len;
        if(sep && x<j){ memcpy(b+len,sep->s,(size_t)sep->len); len+=(size_t)sep->len; }
    }
    RET(0,strv(b,(int)len)); free(b); return 1;
}
LFN(f_tbl_move){ UNUSED_SELF;
    Table *a1=checktab(L,base,nargs,0,"move");
    int f=checkint(L,base,nargs,1,"move");
    int e=checkint(L,base,nargs,2,"move");
    int t=checkint(L,base,nargs,3,"move");
    Table *a2=nargs>=5?checktab(L,base,nargs,4,"move"):a1;
    if(e>=f){
        if(t>e||t<=f||a1!=a2)
            for(int i=0;i<=e-f;i++)
                tab_set(a2,mknum((double)(t+i)),tab_get(a1,mknum((double)(f+i))));
        else
            for(int i=e-f;i>=0;i--)
                tab_set(a2,mknum((double)(t+i)),tab_get(a1,mknum((double)(f+i))));
    }
    RET(0,nargs>=5?AR(4):AR(0)); return 1;
}

void lucL_open_list(void){
/* list methods also serve [] values */
    Table *li=newlib("list"); V.listmeta=li;
    reg(li,"append",f_list_append);   reg(li,"pop",f_list_pop);
    reg(li,"insert",f_list_insert);   reg(li,"remove",f_list_remove);
    reg(li,"len",f_list_len);         reg(li,"contains",f_list_contains);
    reg(li,"indexof",f_list_indexof); reg(li,"clear",f_list_clear);
    reg(li,"extend",f_list_extend);   reg(li,"reverse",f_list_reverse);
    reg(li,"sort",f_list_sort);       reg(li,"concat",f_tbl_concat);
    reg(li,"tostring",f_list_tostring);
/* table */
    Table *t=newlib("table");
    reg(t,"insert",f_tbl_insert);  reg(t,"remove",f_tbl_remove);
    reg(t,"concat",f_tbl_concat);  reg(t,"unpack",f_unpack);
    reg(t,"sort",f_list_sort);
    reg(t,"move",f_tbl_move);
}


/* luc_lib_math.c */
/* math + bit32 lib */
/* math */
static uint64_t rngstate=0x2545F4914F6CDD1DULL;
static double rnd(void){
    rngstate^=rngstate>>12; rngstate^=rngstate<<25; rngstate^=rngstate>>27;
    return (double)((rngstate*2685821657736338717ULL)>>11)/9007199254740992.0;
}
static uint64_t nums_rngstate=0x9E3779B97F4A7C15ULL;
static double nums_rnd(void){
    nums_rngstate^=nums_rngstate>>12; nums_rngstate^=nums_rngstate<<25; nums_rngstate^=nums_rngstate>>27;
    return (double)((nums_rngstate*2685821657736338717ULL)>>11)/9007199254740992.0;
}
#define MATH1(nm,expr) LFN(nm){ UNUSED_SELF; double x=checknum(L,base,nargs,0,"math"); RET(0,mknum(expr)); return 1; }
MATH1(f_m_floor,floor(x)) MATH1(f_m_ceil,ceil(x)) MATH1(f_m_sqrt,sqrt(x))
MATH1(f_m_abs,fabs(x))    MATH1(f_m_sin,sin(x))   MATH1(f_m_cos,cos(x))
MATH1(f_m_tan,tan(x))     MATH1(f_m_asin,asin(x)) MATH1(f_m_acos,acos(x))
MATH1(f_m_exp,exp(x))     MATH1(f_m_atan,atan(x))
MATH1(f_m_round,round(x)) MATH1(f_m_clog,log10(x))
MATH1(f_m_cbrt,cbrt(x))   MATH1(f_m_exp2,exp2(x)) MATH1(f_m_log2,log2(x))
MATH1(f_m_trunc,trunc(x))
MATH1(f_m_sinh,sinh(x))   MATH1(f_m_cosh,cosh(x)) MATH1(f_m_tanh,tanh(x))
MATH1(f_m_asinh,asinh(x)) MATH1(f_m_acosh,acosh(x)) MATH1(f_m_atanh,atanh(x))
MATH1(f_m_radians,x*(3.14159265358979323846/180.0))
MATH1(f_m_degrees,x*(180.0/3.14159265358979323846))
LFN(f_m_sign){ UNUSED_SELF;
    double x=checknum(L,base,nargs,0,"sign");
    RET(0,mknum(isnan(x)?x:(x>0?1:x<0?-1:0))); return 1;
}
LFN(f_m_hypot){ UNUSED_SELF;
    double x=checknum(L,base,nargs,0,"hypot");
    double y=checknum(L,base,nargs,1,"hypot");
    RET(0,mknum(hypot(x,y))); return 1;
}
LFN(f_m_atan2){ UNUSED_SELF;
    double y=checknum(L,base,nargs,0,"atan2");
    double x=checknum(L,base,nargs,1,"atan2");
    RET(0,mknum(atan2(y,x))); return 1;
}
LFN(f_m_log){ UNUSED_SELF;
    double x=checknum(L,base,nargs,0,"log");
    if(nargs>=2){ double b=checknum(L,base,nargs,1,"log"); RET(0,mknum(log(x)/log(b))); }
    else RET(0,mknum(log(x)));
    return 1;
}

static int utf8_width(const unsigned char *s,int remaining){
    unsigned char c=s[0];
    int width;
    if(c<0x80) return 1;
    if(c>=0xC2&&c<=0xDF) width=2;
    else if(c>=0xE0&&c<=0xEF) width=3;
    else if(c>=0xF0&&c<=0xF4) width=4;
    else return 1;
    if(width>remaining) return 1;
    for(int i=1;i<width;i++)
        if((s[i]&0xC0)!=0x80) return 1;
    return width;
}

static Str *math_text(Value v,const char *fn){
    if(v.t!=LT_STR&&v.t!=LT_NUM)
        luc_error("%s: expected a string or number (got %s)",fn,type_name(v));
    return v.t==LT_STR?AS_STR(v):tostr(v);
}

LFN(f_m_length){ UNUSED_SELF;
    Str *s=math_text(AR(0),"math.length");
    int count=0;
    for(int i=0;i<s->len;count++)
        i+=utf8_width((const unsigned char*)s->s+i,s->len-i);
    RET(0,mknum((double)count)); return 1;
}

LFN(f_m_letter){ UNUSED_SELF;
    int index=checkint(L,base,nargs,0,"math.letter");
    Str *s=math_text(AR(1),"math.letter");
    int pos=0, count=0, width=0;
    while(pos<s->len){
        width=utf8_width((const unsigned char*)s->s+pos,s->len-pos);
        if(++count==index) break;
        pos+=width;
    }
    if(index<1||count!=index) luc_error("math.letter: index out of range");
    RET(0,strv(s->s+pos,width)); return 1;
}

LFN(f_m_pow){ UNUSED_SELF;
    RET(0,mknum(pow(checknum(L,base,nargs,0,"pow"),checknum(L,base,nargs,1,"pow")))); return 1; }
LFN(f_m_fmod){ UNUSED_SELF;
    RET(0,mknum(fmod(checknum(L,base,nargs,0,"fmod"),checknum(L,base,nargs,1,"fmod")))); return 1; }
LFN(f_m_modf){ UNUSED_SELF;
    double ip; double fp=modf(checknum(L,base,nargs,0,"modf"),&ip);
    RET(0,mknum(ip)); RET(1,mknum(fp)); return 2; }
static uint64_t math_gcd_u64(uint64_t a,uint64_t b){
    while(b){uint64_t r=a%b;a=b;b=r;}
    return a;
}
static uint64_t math_integer_magnitude(LucState *L,int base,int nargs,int arg,const char *fn){
    double d=checknum(L,base,nargs,arg,fn);
    if(!isfinite(d)||d!=floor(d)||fabs(d)>9007199254740992.0){
        luc_error("math.%s: arguments must be safe integers",fn);
        return 0;
    }
    int64_t n=(int64_t)d;
    return n<0?(uint64_t)(-(n+1))+1:(uint64_t)n;
}
LFN(f_m_gcd){ UNUSED_SELF;
    uint64_t a=math_integer_magnitude(L,base,nargs,0,"gcd");
    uint64_t b=math_integer_magnitude(L,base,nargs,1,"gcd");
    RET(0,mknum((double)math_gcd_u64(a,b))); return 1;
}
LFN(f_m_lcm){ UNUSED_SELF;
    uint64_t a=math_integer_magnitude(L,base,nargs,0,"lcm");
    uint64_t b=math_integer_magnitude(L,base,nargs,1,"lcm");
    uint64_t gcd=math_gcd_u64(a,b),limit=9007199254740992ULL;
    if(!a||!b){RET(0,mknum(0));return 1;}
    uint64_t q=a/gcd;
    if(q>limit/b) luc_error("math.lcm: result exceeds the exact integer range");
    RET(0,mknum((double)(q*b))); return 1;
}
LFN(f_m_max){ UNUSED_SELF;
    if(nargs==1&&AR(0).t==LT_LIST){
        Table *t=AS_TAB(AR(0));
        if(!t->alen){luc_error("math.max: list must not be empty");return 0;}
        if(t->arr[0].t!=LT_NUM){luc_error("math.max: list values must be numbers");return 0;}
        double m=t->arr[0].u.n;
        for(int i=1;i<t->alen;i++){
            if(t->arr[i].t!=LT_NUM){luc_error("math.max: list values must be numbers");return 0;}
            if(t->arr[i].u.n>m) m=t->arr[i].u.n;
        }
        RET(0,mknum(m));return 1;
    }
    double m=checknum(L,base,nargs,0,"max");
    for(int i=1;i<nargs;i++){ double d=checknum(L,base,nargs,i,"max"); if(d>m) m=d; }
    RET(0,mknum(m)); return 1; }
LFN(f_m_min){ UNUSED_SELF;
    if(nargs==1&&AR(0).t==LT_LIST){
        Table *t=AS_TAB(AR(0));
        if(!t->alen){luc_error("math.min: list must not be empty");return 0;}
        if(t->arr[0].t!=LT_NUM){luc_error("math.min: list values must be numbers");return 0;}
        double m=t->arr[0].u.n;
        for(int i=1;i<t->alen;i++){
            if(t->arr[i].t!=LT_NUM){luc_error("math.min: list values must be numbers");return 0;}
            if(t->arr[i].u.n<m) m=t->arr[i].u.n;
        }
        RET(0,mknum(m));return 1;
    }
    double m=checknum(L,base,nargs,0,"min");
    for(int i=1;i<nargs;i++){ double d=checknum(L,base,nargs,i,"min"); if(d<m) m=d; }
    RET(0,mknum(m)); return 1; }
static double *math_copy_values(LucState *L,int base,int nargs,int arg,const char *fn,int *count){
    Value v=AR(arg);
    if(v.t!=LT_LIST){luc_error("math.%s: expected a list",fn);return NULL;}
    Table *t=AS_TAB(v);
    if(t->alen>10000000){luc_error("math.%s: list is too large",fn);return NULL;}
    double *values=(double*)malloc((size_t)(t->alen?t->alen:1)*sizeof(double));
    if(!values){luc_error("math.%s: out of memory",fn);return NULL;}
    for(int i=0;i<t->alen;i++){
        if(t->arr[i].t!=LT_NUM||!isfinite(t->arr[i].u.n)){
            free(values);luc_error("math.%s: values must be finite numbers",fn);return NULL;
        }
        values[i]=t->arr[i].u.n;
    }
    *count=t->alen;
    return values;
}
static int math_double_cmp(const void *pa,const void *pb){
    double a=*(const double*)pa,b=*(const double*)pb;
    return (a>b)-(a<b);
}
static void reg_math_case(Table *t,const char *name,CFn fn){
    char lower[64],upper[64],alllower[64];
    size_t n=strlen(name);
    if(n>=sizeof lower){luc_error("math: function name too long");return;}
    memcpy(lower,name,n+1);memcpy(upper,name,n+1);memcpy(alllower,name,n+1);
    lower[0]=(char)tolower((unsigned char)lower[0]);
    upper[0]=(char)toupper((unsigned char)upper[0]);
    for(size_t i=0;i<n;i++) alllower[i]=(char)tolower((unsigned char)alllower[i]);
    tab_set(t,cstrv(name),mkobj(LT_CFUNC,cfunc_new(fn,name,0)));
    if(strcmp(name,lower))tab_set(t,cstrv(lower),mkobj(LT_CFUNC,cfunc_new(fn,name,0)));
    if(strcmp(name,upper)&&strcmp(lower,upper))tab_set(t,cstrv(upper),mkobj(LT_CFUNC,cfunc_new(fn,name,0)));
    if(strcmp(name,alllower)&&strcmp(lower,alllower))tab_set(t,cstrv(alllower),mkobj(LT_CFUNC,cfunc_new(fn,name,0)));
}
static double math_sorted_quantile(const double *sorted,int n,double q){
    double pos=q*(double)(n-1);
    int lo=(int)floor(pos),hi=(int)ceil(pos);
    return sorted[lo]+(sorted[hi]-sorted[lo])*(pos-(double)lo);
}
LFN(f_m_sum){ UNUSED_SELF;
    double sum=0;
    if(nargs==1&&AR(0).t==LT_LIST){
        Table *t=AS_TAB(AR(0));
        for(int i=0;i<t->alen;i++){
            if(t->arr[i].t!=LT_NUM){luc_error("math.sum: values must be numbers");return 0;}
            sum+=t->arr[i].u.n;
        }
    }else for(int i=0;i<nargs;i++) sum+=checknum(L,base,nargs,i,"sum");
    RET(0,mknum(sum));return 1;
}
LFN(f_m_prod){ UNUSED_SELF;
    double product=1;
    if(nargs==1&&AR(0).t==LT_LIST){
        Table *t=AS_TAB(AR(0));
        for(int i=0;i<t->alen;i++){
            if(t->arr[i].t!=LT_NUM){luc_error("math.prod: values must be numbers");return 0;}
            product*=t->arr[i].u.n;
        }
    }else for(int i=0;i<nargs;i++) product*=checknum(L,base,nargs,i,"prod");
    RET(0,mknum(product));return 1;
}
LFN(f_m_mean){ UNUSED_SELF;
    int n=0; double *v=math_copy_values(L,base,nargs,0,"mean",&n);
    if(n==0){free(v);luc_error("math.mean: list must not be empty");return 0;}
    double sum=0;for(int i=0;i<n;i++)sum+=v[i];
    free(v);RET(0,mknum(sum/(double)n));return 1;
}
LFN(f_m_median){ UNUSED_SELF;
    int n=0; double *v=math_copy_values(L,base,nargs,0,"median",&n);
    if(n==0){free(v);luc_error("math.median: list must not be empty");return 0;}
    qsort(v,(size_t)n,sizeof(double),math_double_cmp);
    double result=n%2?v[n/2]:v[n/2-1]/2.0+v[n/2]/2.0;
    free(v);RET(0,mknum(result));return 1;
}
LFN(f_m_mode){ UNUSED_SELF;
    int n=0; double *v=math_copy_values(L,base,nargs,0,"mode",&n);
    if(n==0){free(v);luc_error("math.mode: list must not be empty");return 0;}
    qsort(v,(size_t)n,sizeof(double),math_double_cmp);
    double best=v[0];int best_count=0;
    for(int i=0;i<n;){
        int j=i+1;while(j<n&&v[j]==v[i])j++;
        if(j-i>best_count){best=v[i];best_count=j-i;}
        i=j;
    }
    free(v);RET(0,mknum(best));return 1;
}
LFN(f_m_variance){ UNUSED_SELF;
    int n=0; double *v=math_copy_values(L,base,nargs,0,"variance",&n);
    if(n==0){free(v);luc_error("math.variance: list must not be empty");return 0;}
    double mean=0;for(int i=0;i<n;i++)mean+=v[i];mean/=(double)n;
    double sum=0;for(int i=0;i<n;i++){double d=v[i]-mean;sum+=d*d;}
    free(v);RET(0,mknum(sum/(double)n));return 1;
}
LFN(f_m_stddev){ UNUSED_SELF;
    int n=0; double *v=math_copy_values(L,base,nargs,0,"stdDev",&n);
    if(n==0){free(v);luc_error("math.stdDev: list must not be empty");return 0;}
    double mean=0;for(int i=0;i<n;i++)mean+=v[i];mean/=(double)n;
    double sum=0;for(int i=0;i<n;i++){double d=v[i]-mean;sum+=d*d;}
    free(v);RET(0,mknum(sqrt(sum/(double)n)));return 1;
}
LFN(f_m_percentile){ UNUSED_SELF;
    double p=checknum(L,base,nargs,1,"percentile");
    int n=0; double *v=math_copy_values(L,base,nargs,0,"percentile",&n);
    if(n==0){free(v);luc_error("math.percentile: list must not be empty");return 0;}
    if(!isfinite(p)||p<0||p>100){free(v);luc_error("math.percentile: percentile must be in [0, 100]");return 0;}
    qsort(v,(size_t)n,sizeof(double),math_double_cmp);
    double result=math_sorted_quantile(v,n,p/100.0);
    free(v);RET(0,mknum(result));return 1;
}
LFN(f_m_quantile){ UNUSED_SELF;
    double q=checknum(L,base,nargs,1,"quantile");
    int n=0; double *v=math_copy_values(L,base,nargs,0,"quantile",&n);
    if(n==0){free(v);luc_error("math.quantile: list must not be empty");return 0;}
    if(!isfinite(q)||q<0||q>1){free(v);luc_error("math.quantile: q must be in [0, 1]");return 0;}
    qsort(v,(size_t)n,sizeof(double),math_double_cmp);
    double result=math_sorted_quantile(v,n,q);
    free(v);RET(0,mknum(result));return 1;
}
LFN(f_m_covariance){ UNUSED_SELF;
    int nx=0,ny=0;double *x=math_copy_values(L,base,nargs,0,"covariance",&nx);
    double *y=math_copy_values(L,base,nargs,1,"covariance",&ny);
    if(nx==0||nx!=ny){free(x);free(y);luc_error("math.covariance: lists must have equal nonzero lengths");return 0;}
    double mx=0,my=0;for(int i=0;i<nx;i++){mx+=x[i];my+=y[i];}
    mx/=(double)nx;my/=(double)nx;
    double sum=0;for(int i=0;i<nx;i++)sum+=(x[i]-mx)*(y[i]-my);
    free(x);free(y);RET(0,mknum(sum/(double)nx));return 1;
}
LFN(f_m_correlation){ UNUSED_SELF;
    int nx=0,ny=0;double *x=math_copy_values(L,base,nargs,0,"correlation",&nx);
    double *y=math_copy_values(L,base,nargs,1,"correlation",&ny);
    if(nx<2||nx!=ny){free(x);free(y);luc_error("math.correlation: lists must have equal lengths >= 2");return 0;}
    double mx=0,my=0;for(int i=0;i<nx;i++){mx+=x[i];my+=y[i];}
    mx/=(double)nx;my/=(double)nx;
    double cross=0,sx=0,sy=0;
    for(int i=0;i<nx;i++){double dx=x[i]-mx,dy=y[i]-my;cross+=dx*dy;sx+=dx*dx;sy+=dy*dy;}
    free(x);free(y);
    if(sx==0||sy==0){luc_error("math.correlation: inputs must have nonzero variance");return 0;}
    RET(0,mknum(cross/sqrt(sx*sy)));return 1;
}
LFN(f_m_average_weighted){ UNUSED_SELF;
    int nv=0,nw=0;double *v=math_copy_values(L,base,nargs,0,"averageWeighted",&nv);
    double *w=math_copy_values(L,base,nargs,1,"averageWeighted",&nw);
    if(nv==0||nv!=nw){free(v);free(w);luc_error("math.averageWeighted: lists must have equal nonzero lengths");return 0;}
    double weighted=0,total=0;
    for(int i=0;i<nv;i++){weighted+=v[i]*w[i];total+=w[i];}
    free(v);free(w);
    if(total==0){luc_error("math.averageWeighted: weights must not sum to zero");return 0;}
    RET(0,mknum(weighted/total));return 1;
}
LFN(f_m_histogram){ UNUSED_SELF;
    int n=0;double *v=math_copy_values(L,base,nargs,0,"histogram",&n);
    int bins=checkint(L,base,nargs,1,"histogram");
    if(n==0){free(v);luc_error("math.histogram: list must not be empty");return 0;}
    if(bins<1||bins>1000000){free(v);luc_error("math.histogram: bins must be in [1, 1000000]");return 0;}
    double lo=v[0],hi=v[0];
    for(int i=1;i<n;i++){if(v[i]<lo)lo=v[i];if(v[i]>hi)hi=v[i];}
    if(lo==hi){lo-=0.5;hi+=0.5;}
    if(!isfinite(hi-lo)||hi<=lo){free(v);luc_error("math.histogram: data range is too large");return 0;}
    double width=(hi-lo)/(double)bins;
    Table *counts=tab_new(1),*edges=tab_new(1);
    for(int i=0;i<bins;i++)list_push(counts,mknum(0));
    for(int i=0;i<=bins;i++)list_push(edges,mknum(lo+width*(double)i));
    for(int i=0;i<n;i++){
        int bin=v[i]==hi?bins-1:(int)((v[i]-lo)/width);
        if(bin<0)bin=0;if(bin>=bins)bin=bins-1;
        counts->arr[bin]=mknum(counts->arr[bin].u.n+1);
    }
    free(v);RET(0,mkobj(LT_LIST,counts));RET(1,mkobj(LT_LIST,edges));return 2;
}
LFN(f_m_random){ UNUSED_SELF;
    double r=rnd();
    if(nargs==0){ RET(0,mknum(r)); return 1; }
    if(nargs==1){ int u=checkint(L,base,nargs,0,"random");
        RET(0,mknum((double)(1+(int)(r*u)))); return 1; }
    int lo=checkint(L,base,nargs,0,"random"), hi=checkint(L,base,nargs,1,"random");
    RET(0,mknum((double)(lo+(int)(r*(hi-lo+1))))); return 1;
}
LFN(f_m_randomseed){ UNUSED_SELF;
    rngstate=(uint64_t)(int64_t)checknum(L,base,nargs,0,"randomseed")|1ULL; return 0; }

static double nums_normal(void){
    double u1;
    do { u1=nums_rnd(); } while(u1<=0.0);
    return sqrt(-2.0*log(u1))*cos(6.2831853071795864769*nums_rnd());
}
LFN(f_nums_random){ UNUSED_SELF;
    if(nargs) luc_error("random.Random: expected no arguments");
    RET(0,mknum(nums_rnd())); return 1;
}
LFN(f_nums_randomint){ UNUSED_SELF;
    int lo=checkint(L,base,nargs,0,"random.RandomInt");
    int hi=checkint(L,base,nargs,1,"random.RandomInt");
    if(nargs!=2) luc_error("random.RandomInt: expected two arguments");
    if(hi<lo) luc_error("random.RandomInt: upper bound must be >= lower bound");
    uint64_t span=(uint64_t)((int64_t)hi-(int64_t)lo)+1;
    uint64_t offset=(uint64_t)(nums_rnd()*(double)span);
    if(offset>=span) offset=span-1;
    RET(0,mknum((double)((int64_t)lo+(int64_t)offset))); return 1;
}
LFN(f_nums_uniform){ UNUSED_SELF;
    double lo=checknum(L,base,nargs,0,"random.Uniform");
    double hi=checknum(L,base,nargs,1,"random.Uniform");
    if(nargs!=2) luc_error("random.Uniform: expected two arguments");
    if(!isfinite(lo)||!isfinite(hi)||hi<lo)
        luc_error("random.Uniform: bounds must be finite and upper >= lower");
    RET(0,mknum(lo+(hi-lo)*nums_rnd())); return 1;
}
static Table *nums_check_list(LucState *L,int base,int nargs,int arg,const char *fn){
    Value v=AR(arg);
    if(v.t!=LT_LIST) luc_error("%s: expected a list (got %s)",fn,type_name(v));
    return AS_TAB(v);
}
LFN(f_nums_choice){ UNUSED_SELF;
    Table *t=nums_check_list(L,base,nargs,0,"random.Choice");
    if(nargs!=1) luc_error("random.Choice: expected one argument");
    if(t->alen==0) luc_error("random.Choice: cannot choose from an empty list");
    int i=(int)(nums_rnd()*(double)t->alen);
    if(i>=t->alen) i=t->alen-1;
    RET(0,t->arr[i]); return 1;
}
LFN(f_nums_shuffle){ UNUSED_SELF;
    Table *t=nums_check_list(L,base,nargs,0,"random.Shuffle");
    if(nargs!=1) luc_error("random.Shuffle: expected one argument");
    for(int i=t->alen-1;i>0;i--){
        int j=(int)(nums_rnd()*(double)(i+1));
        if(j!=i){ Value v=t->arr[i]; t->arr[i]=t->arr[j]; t->arr[j]=v; }
    }
    RET(0,AR(0)); return 1;
}
LFN(f_nums_permutation){ UNUSED_SELF;
    Table *src=nums_check_list(L,base,nargs,0,"random.Permutation");
    if(nargs!=1) luc_error("random.Permutation: expected one argument");
    Table *dst=tab_new(1);
    for(int i=0;i<src->alen;i++) list_push(dst,src->arr[i]);
    for(int i=dst->alen-1;i>0;i--){
        int j=(int)(nums_rnd()*(double)(i+1));
        if(j!=i){ Value v=dst->arr[i]; dst->arr[i]=dst->arr[j]; dst->arr[j]=v; }
    }
    RET(0,mkobj(LT_LIST,dst)); return 1;
}
LFN(f_nums_seed){ UNUSED_SELF;
    int seed=checkint(L,base,nargs,0,"random.Seed");
    if(nargs!=1) luc_error("random.Seed: expected one argument");
    nums_rngstate=(uint64_t)(int64_t)seed;
    if(nums_rngstate==0) nums_rngstate=0x9E3779B97F4A7C15ULL;
    return 0;
}
LFN(f_nums_normal){ UNUSED_SELF;
    double mean=checknum(L,base,nargs,0,"random.Normal");
    double sd=checknum(L,base,nargs,1,"random.Normal");
    if(nargs!=2) luc_error("random.Normal: expected mean and standard deviation");
    if(!isfinite(mean)||!isfinite(sd)||sd<0)
        luc_error("random.Normal: mean must be finite and standard deviation finite and >= 0");
    RET(0,mknum(mean+sd*nums_normal())); return 1;
}
LFN(f_nums_binomial){ UNUSED_SELF;
    int n=checkint(L,base,nargs,0,"random.Binomial");
    double p=checknum(L,base,nargs,1,"random.Binomial");
    if(nargs!=2) luc_error("random.Binomial: expected trial count and probability");
    if(n<0||!isfinite(p)||p<0||p>1)
        luc_error("random.Binomial: trial count must be >= 0 and probability in [0, 1]");
    int successes=0;
    for(int i=0;i<n;i++) if(nums_rnd()<p) successes++;
    RET(0,mknum((double)successes)); return 1;
}
static double nums_poisson(double lambda){
    if(lambda==0.0) return 0.0;
    if(lambda<10.0){
        double limit=exp(-lambda), product=1.0;
        int count=0;
        do { count++; product*=nums_rnd(); } while(product>limit);
        return (double)(count-1);
    }
    {
        double root=sqrt(lambda);
        double b=0.931+2.53*root;
        double a=-0.059+0.02483*b;
        double inv_alpha=1.1239+1.1328/(b-3.4);
        double vr=0.9277-3.6224/(b-2.0);
        for(;;){
            double u=nums_rnd()-0.5, v=nums_rnd();
            double us=0.5-fabs(u);
            if(us<=0.0) continue;
            double k=floor((2.0*a/us+b)*u+lambda+0.43);
            if(us>=0.07&&v<=vr) return k;
            if(k<0.0||(us<0.013&&v>us)) continue;
            if(log(v*inv_alpha/(a/(us*us)+b))<=
               -lambda+k*log(lambda)-lgamma(k+1.0)) return k;
        }
    }
}
LFN(f_nums_poisson){ UNUSED_SELF;
    double lambda=checknum(L,base,nargs,0,"random.Poisson");
    if(nargs!=1) luc_error("random.Poisson: expected one argument");
    if(!isfinite(lambda)||lambda<0||lambda>1.0e12)
        luc_error("random.Poisson: mean must be finite and in [0, 1e12]");
    RET(0,mknum(nums_poisson(lambda))); return 1;
}
LFN(f_nums_exponential){ UNUSED_SELF;
    double rate=checknum(L,base,nargs,0,"random.Exponential");
    if(nargs!=1) luc_error("random.Exponential: expected one argument");
    if(!isfinite(rate)||rate<=0)
        luc_error("random.Exponential: rate must be finite and > 0");
    RET(0,mknum(-log1p(-nums_rnd())/rate)); return 1;
}
LFN(f_nums_gaussian){ UNUSED_SELF;
    if(nargs) luc_error("random.Gaussian: expected no arguments");
    RET(0,mknum(nums_normal())); return 1;
}
LFN(f_nums_randombytes){ UNUSED_SELF;
    int n=checkint(L,base,nargs,0,"random.RandomBytes");
    if(nargs!=1) luc_error("random.RandomBytes: expected one argument");
    if(n<0){ luc_error("random.RandomBytes: length must be >= 0"); return 0; }
    size_t size=(size_t)n;
    char *bytes=(char*)malloc(size?size:1);
    if(!bytes) luc_error("random.RandomBytes: out of memory");
#if defined(_WIN32)
    for(int i=0;i<n;i++){
        unsigned int value;
        if(rand_s(&value)!=0){ free(bytes); luc_error("random.RandomBytes: secure random source failed"); }
        bytes[i]=(char)(value&0xFFu);
    }
#else
    FILE *source=fopen("/dev/urandom","rb");
    if(!source){ free(bytes); luc_error("random.RandomBytes: cannot open secure random source"); }
    size_t got=fread(bytes,1,(size_t)n,source);
    int failed=(got!=(size_t)n)||ferror(source);
    fclose(source);
    if(failed){ free(bytes); luc_error("random.RandomBytes: secure random source failed"); }
#endif
    Value result=mkobj(LT_STR,str_new(bytes,n));
    free(bytes);
    RET(0,result); return 1;
}
static void reg_nums_random(Table *t,const char *name,CFn fn){
    char lower[64], lowercase[64];
    size_t n=strlen(name);
    if(n>=sizeof lower){ luc_error("nums: random function name is too long"); return; }
    memcpy(lower,name,n+1);
    memcpy(lowercase,name,n+1);
    lower[0]=(char)tolower((unsigned char)lower[0]);
    for(size_t i=0;i<n;i++) lowercase[i]=(char)tolower((unsigned char)lowercase[i]);
    reg(t,name,fn);
    if(strcmp(name,lower)!=0) reg(t,lower,fn);
    if(strcmp(name,lowercase)!=0&&strcmp(lower,lowercase)!=0) reg(t,lowercase,fn);
}

/* !karatsuba big-int *: naive vs Karatsuba. */
#define KBASE 1000000000u
#define KARAT_LIMBS 32

typedef struct { uint32_t *d; int n; } Big;  /* base-1e9 limbs, LE */

static void big_free(Big *b){ if(b->d) free(b->d); b->d=NULL; b->n=0; }
static int big_is_zero(const Big *b){
    if(b->n<=0) return 1;
    for(int i=0;i<b->n;i++) if(b->d[i]) return 0;
    return 1;
}
static void big_trim(Big *b){ while(b->n>1 && b->d[b->n-1]==0) b->n--; }

static int big_is_intstr(const char *s,int len){
    int i=0;
    while(i<len && (s[i]==' '||s[i]=='\t')) i++;
    if(i<len && (s[i]=='+'||s[i]=='-')) i++;
    int nd=0;
    while(i<len && s[i]>='0'&&s[i]<='9'){ i++; nd++; }
    while(i<len && (s[i]==' '||s[i]=='\t')) i++;
    return nd>0 && i==len;
}

/* significant digits (skip sign/blanks/zeros) */
static int big_sigdigits(const char *s,int len){
    int i=0;
    while(i<len && (s[i]==' '||s[i]=='\t')) i++;
    if(i<len && (s[i]=='+'||s[i]=='-')) i++;
    while(i<len && s[i]=='0') i++;
    int nd=0;
    while(i<len && s[i]>='0'&&s[i]<='9'){ i++; nd++; }
    return nd;
}

static int big_from_str(const char *s,int len,Big *b,int *neg){
    int i=0;
    while(i<len && (s[i]==' '||s[i]=='\t')) i++;
    int sn=0;
    if(i<len && (s[i]=='+'||s[i]=='-')){ sn=(s[i]=='-'); i++; }
    int ds=i;
    while(ds<len && s[ds]=='0') ds++;
    int de=i;
    while(de<len && s[de]>='0'&&s[de]<='9') de++;
    if(de==ds){ b->d=(uint32_t*)malloc(sizeof(uint32_t)); if(!b->d) return 0;
        b->d[0]=0; b->n=1; *neg=0; return 1; }
    int ndig=de-ds, nl=(ndig+8)/9;
    b->d=(uint32_t*)calloc((size_t)nl,sizeof(uint32_t)); if(!b->d) return 0;
    b->n=nl;
    int pos=de;
    for(int k=0;k<nl;k++){
        int st=pos-9; if(st<ds) st=ds;
        uint32_t v=0;
        for(int j=st;j<pos;j++) v=v*10u+(uint32_t)(s[j]-'0');
        b->d[k]=v; pos=st;
    }
    big_trim(b);
    *neg=sn && !big_is_zero(b);
    return 1;
}

static int big_from_num(double d,Big *b,int *neg){
    if(d!=d || d==HUGE_VAL || d==-HUGE_VAL || d!=floor(d)) return 0;
    char tmp[64];
    snprintf(tmp,sizeof tmp,"%.0f",d);
    return big_from_str(tmp,(int)strlen(tmp),b,neg);
}

static int big_add(Big *r,const Big *a,const Big *b){
    int n=a->n>b->n?a->n:b->n;
    r->d=(uint32_t*)calloc((size_t)n+1,sizeof(uint32_t)); if(!r->d) return 0;
    uint64_t c=0;
    for(int i=0;i<n;i++){
        uint64_t t=c;
        if(i<a->n) t+=(uint64_t)a->d[i];
        if(i<b->n) t+=(uint64_t)b->d[i];
        r->d[i]=(uint32_t)(t%KBASE); c=t/KBASE;
    }
    r->d[n]=(uint32_t)c; r->n=n+1; big_trim(r);
    return 1;
}

/* needs a>=b */
static int big_sub(Big *r,const Big *a,const Big *b){
    r->d=(uint32_t*)calloc((size_t)a->n,sizeof(uint32_t)); if(!r->d) return 0;
    int64_t c=0;
    for(int i=0;i<a->n;i++){
        int64_t t=(int64_t)a->d[i]-c-(i<b->n?(int64_t)b->d[i]:0);
        if(t<0){ t+=(int64_t)KBASE; c=1; } else c=0;
        r->d[i]=(uint32_t)t;
    }
    r->n=a->n; big_trim(r);
    return 1;
}

static int big_shl(Big *r,const Big *a,int k){
    if(big_is_zero(a)||k<=0){
        int n=k<=0?a->n:1;
        r->d=(uint32_t*)calloc((size_t)(n>0?n:1),sizeof(uint32_t)); if(!r->d) return 0;
        if(k<=0 && a->n>0) memcpy(r->d,a->d,(size_t)a->n*sizeof(uint32_t));
        r->n=n>0?n:1; big_trim(r);
        return 1;
    }
    r->d=(uint32_t*)calloc((size_t)a->n+k,sizeof(uint32_t)); if(!r->d) return 0;
    memcpy(r->d+k,a->d,(size_t)a->n*sizeof(uint32_t));
    r->n=a->n+k; big_trim(r);
    return 1;
}

static int big_mul_naive(Big *r,const Big *a,const Big *b){
    if(big_is_zero(a)||big_is_zero(b)){
        r->d=(uint32_t*)calloc(1,sizeof(uint32_t)); if(!r->d) return 0;
        r->d[0]=0; r->n=1; return 1;
    }
    int n=a->n+b->n;
    r->d=(uint32_t*)calloc((size_t)n,sizeof(uint32_t)); if(!r->d) return 0;
    r->n=n;
    for(int i=0;i<a->n;i++){
        uint64_t c=0;
        for(int j=0;j<b->n;j++){
            uint64_t t=(uint64_t)a->d[i]*(uint64_t)b->d[j]+r->d[i+j]+c;
            r->d[i+j]=(uint32_t)(t%KBASE); c=t/KBASE;
        }
        r->d[i+b->n]=(uint32_t)((uint64_t)r->d[i+b->n]+c);
    }
    /* carry leftovers from direct add */
    for(int i=0;i+1<n;i++){
        if(r->d[i]>=KBASE){ r->d[i+1]+=(uint32_t)(r->d[i]/KBASE); r->d[i]%=KBASE; }
    }
    big_trim(r);
    return 1;
}

/* split at k limbs: lo=[0,k), hi=[k,n) */
static int big_split(const Big *s,int k,Big *lo,Big *hi){
    int nl=s->n<k?s->n:k, nh=s->n-nl;
    lo->d=(uint32_t*)calloc((size_t)(nl>0?nl:1),sizeof(uint32_t));
    hi->d=(uint32_t*)calloc((size_t)(nh>0?nh:1),sizeof(uint32_t));
    if(!lo->d||!hi->d){ free(lo->d); free(hi->d); return 0; }
    if(nl>0) memcpy(lo->d,s->d,(size_t)nl*sizeof(uint32_t));
    if(nh>0) memcpy(hi->d,s->d+nl,(size_t)nh*sizeof(uint32_t));
    lo->n=nl>0?nl:1; hi->n=nh>0?nh:1;
    big_trim(lo); big_trim(hi);
    return 1;
}

/* NTT multiplication, O(n log n): for operands past NTT_LIMBS limbs Karatsuba's
   O(n^1.585) loses.  Limbs are split into base-1000 digits, convolved modulo two
   NTT primes and recombined with CRT: a coefficient is at most len * 999^2, below
   p1*p2 ~ 4.7e17 for every length the primes allow (2^23 points = 8M digits each,
   about 25 million decimal digits per operand; larger falls back to Karatsuba). */
#define NTT_LIMBS 2200   /* ~20K decimal digits: measured crossover vs Karatsuba */
#define NTT_LOG_MAX 23
static const uint32_t NTT_P1=998244353u;   /* 119*2^23+1, generator 3 */
static const uint32_t NTT_P2=469762049u;   /*   7*2^26+1, generator 3 */
static uint32_t ntt_pow(uint64_t b,uint64_t e,uint32_t m){
    uint64_t r=1; b%=m;
    while(e){ if(e&1) r=r*b%m; b=b*b%m; e>>=1; }
    return (uint32_t)r;
}
static void ntt_run(uint32_t *a,int n,int inv,uint32_t p){
    for(int i=1,j=0;i<n;i++){
        int bit=n>>1;
        for(;j&bit;bit>>=1) j^=bit;
        j^=bit;
        if(i<j){ uint32_t t=a[i]; a[i]=a[j]; a[j]=t; }
    }
    for(int len=2;len<=n;len<<=1){
        uint32_t w=ntt_pow(3,(p-1)/(uint32_t)len,p);
        if(inv) w=ntt_pow(w,p-2,p);
        int half=len>>1;
        /* twiddles for this stage, computed once */
        uint32_t *tw=(uint32_t*)malloc(sizeof(uint32_t)*(size_t)half);
        if(!tw) return;
        tw[0]=1;
        for(int k=1;k<half;k++) tw[k]=(uint32_t)((uint64_t)tw[k-1]*w%p);
        for(int i=0;i<n;i+=len){
            for(int k=0;k<half;k++){
                uint32_t u=a[i+k];
                uint32_t v=(uint32_t)((uint64_t)a[i+k+half]*tw[k]%p);
                uint32_t x=u+v; if(x>=p) x-=p;
                uint32_t y=u+p-v; if(y>=p) y-=p;
                a[i+k]=x; a[i+k+half]=y;
            }
        }
        free(tw);
    }
    if(inv){
        uint32_t ni=ntt_pow((uint32_t)n,p-2,p);
        for(int i=0;i<n;i++) a[i]=(uint32_t)((uint64_t)a[i]*ni%p);
    }
}
/* 1 = done, 0 = out of memory, -1 = too large for the NTT (caller uses Karatsuba) */
static int big_mul_ntt(Big *r,const Big *a,const Big *b){
    int na=a->n*3, nb=b->n*3, need=na+nb-1, n=1, lg=0;
    while(n<need){ n<<=1; lg++; }
    if(lg>NTT_LOG_MAX) return -1;
    uint32_t *a1=(uint32_t*)calloc((size_t)n,4), *b1=(uint32_t*)calloc((size_t)n,4);
    uint32_t *a2=(uint32_t*)calloc((size_t)n,4), *b2=(uint32_t*)calloc((size_t)n,4);
    if(!a1||!b1||!a2||!b2){ free(a1); free(b1); free(a2); free(b2); return 0; }
    for(int i=0;i<a->n;i++){ uint32_t v=a->d[i];
        a1[3*i]=v%1000u; a1[3*i+1]=(v/1000u)%1000u; a1[3*i+2]=v/1000000u; }
    for(int i=0;i<b->n;i++){ uint32_t v=b->d[i];
        b1[3*i]=v%1000u; b1[3*i+1]=(v/1000u)%1000u; b1[3*i+2]=v/1000000u; }
    memcpy(a2,a1,(size_t)n*4); memcpy(b2,b1,(size_t)n*4);
    ntt_run(a1,n,0,NTT_P1); ntt_run(b1,n,0,NTT_P1);
    ntt_run(a2,n,0,NTT_P2); ntt_run(b2,n,0,NTT_P2);
    for(int i=0;i<n;i++){
        a1[i]=(uint32_t)((uint64_t)a1[i]*b1[i]%NTT_P1);
        a2[i]=(uint32_t)((uint64_t)a2[i]*b2[i]%NTT_P2);
    }
    free(b1); free(b2);
    ntt_run(a1,n,1,NTT_P1); ntt_run(a2,n,1,NTT_P2);
    /* CRT + carries in base 1000, then pack 3 digits per base-1e9 limb */
    int nl=(need+2)/3+2;
    r->d=(uint32_t*)calloc((size_t)nl,sizeof(uint32_t));
    if(!r->d){ free(a1); free(a2); return 0; }
    const uint64_t inv12=ntt_pow(NTT_P1,NTT_P2-2,NTT_P2);   /* P1^-1 mod P2 */
    uint64_t carry=0;
    for(int k=0;k<nl*3;k++){
        uint64_t c=0;
        if(k<need){
            uint64_t r1=a1[k], r2=a2[k];
            uint64_t t=(r2+NTT_P2-r1%NTT_P2)%NTT_P2*inv12%NTT_P2;
            c=r1+(uint64_t)NTT_P1*t;
        }
        c+=carry;
        uint32_t digit=(uint32_t)(c%1000u); carry=c/1000u;
        int li=k/3, sh=k%3;
        r->d[li]+=digit*(sh==0?1u:sh==1?1000u:1000000u);
    }
    free(a1); free(a2);
    r->n=nl; big_trim(r);
    return 1;
}

static int big_kmul(Big *r,const Big *a,const Big *b){
    if(big_is_zero(a)||big_is_zero(b)){
        r->d=(uint32_t*)calloc(1,sizeof(uint32_t)); if(!r->d) return 0;
        r->d[0]=0; r->n=1; return 1;
    }
    int m=a->n<b->n?a->n:b->n;
    if(m<KARAT_LIMBS) return big_mul_naive(r,a,b);
    if(m>=NTT_LIMBS){
        int rc=big_mul_ntt(r,a,b);
        if(rc>=0) return rc;
    }
    int mx=a->n>b->n?a->n:b->n;
    int k=mx/2; if(k<1) k=1;
    Big a0,a1,b0,b1;
    if(!big_split(a,k,&a0,&a1)) return 0;
    if(!big_split(b,k,&b0,&b1)){ big_free(&a0); big_free(&a1); return 0; }
    Big z0,z2,s1,s2,p,t1,t2,r1,r2;
    memset(&z0,0,sizeof z0); memset(&z2,0,sizeof z2); memset(&s1,0,sizeof s1);
    memset(&s2,0,sizeof s2); memset(&p,0,sizeof p); memset(&t1,0,sizeof t1);
    memset(&t2,0,sizeof t2); memset(&r1,0,sizeof r1); memset(&r2,0,sizeof r2);
    int ok=big_kmul(&z0,&a0,&b0)
        && big_kmul(&z2,&a1,&b1)
        && big_add(&s1,&a0,&a1)
        && big_add(&s2,&b0,&b1)
        && big_kmul(&p,&s1,&s2)
        && big_sub(&t1,&p,&z0)      /* p >= z0+z2 mathematically */
        && big_sub(&t2,&t1,&z2)
        && big_shl(&r1,&t2,k)
        && big_shl(&r2,&z2,2*k)
        && big_add(r,&z0,&r1)
        && big_add(&t1,r,&r2)
        && (big_free(r), *r=t1, 1);
    big_free(&a0); big_free(&a1); big_free(&b0); big_free(&b1);
    big_free(&z0); big_free(&z2); big_free(&s1); big_free(&s2);
    big_free(&p); big_free(&t2); big_free(&r1); big_free(&r2);
    if(!ok){ big_free(&t1); return 0; }
    return 1;
}

static int big_mul(Big *r,const Big *a,const Big *b){ return big_kmul(r,a,b); }

/* decimal string (malloc'd); neg unless zero */
static int big_to_str(const Big *a,int neg,char **out,int *slen){
    char msd[16];
    int m=snprintf(msd,sizeof msd,"%u",a->n>0?a->d[a->n-1]:0);
    int neg1=(neg && !big_is_zero(a))?1:0;
    int total=neg1+m+(a->n-1)*9;
    char *s=(char*)malloc((size_t)total+1); if(!s) return 0;
    int o=0;
    if(neg1) s[o++]='-';
    memcpy(s+o,msd,(size_t)m); o+=m;
    for(int i=a->n-2;i>=0;i--){ snprintf(s+o,10,"%09u",a->d[i]); o+=9; }
    s[o]=0;
    *out=s; *slen=o;
    return 1;
}

/* big MUL path for integer strings; force skips size check. */
int luc_try_bigmul(Value x,Value y,int force,Value *out){
    if(x.t!=LT_STR||y.t!=LT_STR) return 0;
    Str *sa=AS_STR(x), *sb=AS_STR(y);
    if(!big_is_intstr(sa->s,sa->len)||!big_is_intstr(sb->s,sb->len)) return 0;
    if(!force && big_sigdigits(sa->s,sa->len)<=15 && big_sigdigits(sb->s,sb->len)<=15)
        return 0;
    Big a,b; int na,nb;
    memset(&a,0,sizeof a); memset(&b,0,sizeof b);
    if(!big_from_str(sa->s,sa->len,&a,&na)) return 0;
    if(!big_from_str(sb->s,sb->len,&b,&nb)){ big_free(&a); return 0; }
    Big r; memset(&r,0,sizeof r);
    int ok=big_mul(&r,&a,&b);
    int neg=(na!=nb) && ok && !big_is_zero(&r);
    char *s=NULL; int sl=0;
    if(ok) ok=big_to_str(&r,neg,&s,&sl);
    big_free(&a); big_free(&b); big_free(&r);
    if(!ok){ free(s); return 0; }
    *out=strv(s,sl);
    free(s);
    return 1;
}

LFN(f_m_karatsuba){ UNUSED_SELF;
    if(nargs<1) luc_error("bad argument #1 to 'karatsuba' (value expected)");
    Big acc; int neg=0;
    acc.d=(uint32_t*)malloc(sizeof(uint32_t)); if(!acc.d) luc_error("karatsuba: out of memory");
    acc.d[0]=1; acc.n=1;
    for(int i=0;i<nargs;i++){
        Value v=AR(i);
        Big b; int bn=0;
        memset(&b,0,sizeof b);
        if(v.t==LT_STR){
            Str *s=AS_STR(v);
            if(!big_is_intstr(s->s,s->len)||!big_from_str(s->s,s->len,&b,&bn))
                luc_error("karatsuba: argument #%d is not an integer",i+1);
        } else if(v.t==LT_NUM){
            if(!big_from_num(v.u.n,&b,&bn))
                luc_error("karatsuba: argument #%d is not an integer",i+1);
        } else luc_error("karatsuba: argument #%d must be an integer or integer string (got %s)",
                         i+1,type_name(v));
        if(bn) neg=!neg;
        Big r; memset(&r,0,sizeof r);
        if(!big_mul(&r,&acc,&b)){ big_free(&acc); big_free(&b); luc_error("karatsuba: out of memory"); }
        big_free(&acc); big_free(&b);
        acc=r;
    }
    int nz=big_is_zero(&acc);
    char *s=NULL; int sl=0;
    if(!big_to_str(&acc,(neg && !nz),&s,&sl)){ big_free(&acc); luc_error("karatsuba: out of memory"); }
    Value rv=strv(s,sl);
    free(s); big_free(&acc);
    RET(0,rv); return 1;
}

/* exact big-integer helpers built on big_mul (naive / Karatsuba / NTT by size) */
static int big_set_u32(Big *b,uint32_t v){
    b->d=(uint32_t*)malloc(2*sizeof(uint32_t)); if(!b->d) return 0;
    b->d[0]=v%KBASE; b->d[1]=v/KBASE; b->n=2; big_trim(b); return 1;
}
/* one integer argument: number or integer string */
static void big_arg(LucState *L,int base,int nargs,int i,const char *fn,Big *b,int *neg){
    Value v=AR(i);
    memset(b,0,sizeof *b); *neg=0;
    if(v.t==LT_STR){
        Str *s=AS_STR(v);
        if(!big_is_intstr(s->s,s->len)||!big_from_str(s->s,s->len,b,neg))
            luc_error("%s: argument #%d is not an integer",fn,i+1);
    } else if(v.t==LT_NUM){
        if(!big_from_num(v.u.n,b,neg)) luc_error("%s: argument #%d is not an integer",fn,i+1);
    } else luc_error("%s: argument #%d must be an integer or integer string (got %s)",
                     fn,i+1,type_name(v));
}
static Value big_result(Big *r,int neg,const char *fn){
    char *s=NULL; int sl=0;
    if(!big_to_str(r,neg && !big_is_zero(r),&s,&sl)){ big_free(r); luc_error("%s: out of memory",fn); }
    Value rv=strv(s,sl);
    free(s); big_free(r);
    return rv;
}
/* math.bigpow(a, n): exact a^n for an integer a and integer n >= 0, as a string */
LFN(f_m_bigpow){ UNUSED_SELF;
    if(nargs<2) luc_error("bad argument #2 to 'bigpow' (exponent expected)");
    double e=checknum(L,base,nargs,1,"bigpow");
    if(e<0 || e!=floor(e) || e>4294967295.0) luc_error("bigpow: exponent must be an integer >= 0");
    Big a; int neg;
    big_arg(L,base,nargs,0,"bigpow",&a,&neg);
    uint64_t n=(uint64_t)e;
    Big r; if(!big_set_u32(&r,1)){ big_free(&a); luc_error("bigpow: out of memory"); }
    int rneg = neg && (n&1);
    while(n){                                   /* square-and-multiply */
        if(n&1){
            Big t; memset(&t,0,sizeof t);
            if(!big_mul(&t,&r,&a)){ big_free(&a); big_free(&r); luc_error("bigpow: out of memory"); }
            big_free(&r); r=t;
        }
        n>>=1;
        if(n){
            Big t; memset(&t,0,sizeof t);
            if(!big_mul(&t,&a,&a)){ big_free(&a); big_free(&r); luc_error("bigpow: out of memory"); }
            big_free(&a); a=t;
        }
    }
    big_free(&a);
    RET(0,big_result(&r,rneg,"bigpow")); return 1;
}
/* product lo*(lo+1)*...*hi by halving the range: balanced operands keep the fast
   multiplications busy (one long chain would be O(n^2)) */
static int big_range_prod(Big *r,uint32_t lo,uint32_t hi){
    if(hi-lo<16){
        uint64_t acc=1; int ok=big_set_u32(r,1);
        for(uint32_t k=lo;ok && k<=hi;k++){
            if(acc*(uint64_t)k >= (uint64_t)KBASE){
                Big s,t; memset(&t,0,sizeof t);
                if(!big_set_u32(&s,(uint32_t)acc)) return 0;
                ok=big_mul(&t,r,&s); big_free(&s); big_free(r); *r=t; acc=1;
            }
            acc*=k;
        }
        if(ok && acc>1){
            Big s,t; memset(&t,0,sizeof t);
            if(!big_set_u32(&s,(uint32_t)acc)) return 0;
            ok=big_mul(&t,r,&s); big_free(&s); big_free(r); *r=t;
        }
        return ok;
    }
    uint32_t mid=lo+(hi-lo)/2;
    Big x,y; memset(&x,0,sizeof x); memset(&y,0,sizeof y);
    if(!big_range_prod(&x,lo,mid)) return 0;
    if(!big_range_prod(&y,mid+1,hi)){ big_free(&x); return 0; }
    int ok=big_mul(r,&x,&y);
    big_free(&x); big_free(&y);
    return ok;
}
/* math.factorial(n): exact n! as a string (n integer, 0 <= n <= 10000000) */
LFN(f_m_factorial){ UNUSED_SELF;
    double n=checknum(L,base,nargs,0,"factorial");
    if(n<0 || n!=floor(n) || n>10000000.0) luc_error("factorial: n must be an integer in 0..10000000");
    Big r; memset(&r,0,sizeof r);
    int ok = n<2? big_set_u32(&r,1) : big_range_prod(&r,2,(uint32_t)n);
    if(!ok){ big_free(&r); luc_error("factorial: out of memory"); }
    RET(0,big_result(&r,0,"factorial")); return 1;
}

/* bit32 */
LFN(f_b_band){ UNUSED_SELF;
    uint32_t r=0xFFFFFFFFu;
    for(int i=0;i<nargs;i++) r&=checku32(L,base,nargs,i,"band");
    RET(0,mknum((double)r)); return 1; }
LFN(f_b_bor){ UNUSED_SELF;
    uint32_t r=0;
    for(int i=0;i<nargs;i++) r|=checku32(L,base,nargs,i,"bor");
    RET(0,mknum((double)r)); return 1; }
LFN(f_b_bxor){ UNUSED_SELF;
    uint32_t r=0;
    for(int i=0;i<nargs;i++) r^=checku32(L,base,nargs,i,"bxor");
    RET(0,mknum((double)r)); return 1; }
LFN(f_b_bnot){ UNUSED_SELF;
    RET(0,mknum((double)(uint32_t)~checku32(L,base,nargs,0,"bnot"))); return 1; }
LFN(f_b_lshift){ UNUSED_SELF;
    uint32_t a=checku32(L,base,nargs,0,"lshift"); int n=checkint(L,base,nargs,1,"lshift");
    RET(0,mknum((double)(uint32_t)(n<=-32||n>=32?0:(n>=0? a<<n : a>>(-n))))); return 1; }
LFN(f_b_rshift){ UNUSED_SELF;
    uint32_t a=checku32(L,base,nargs,0,"rshift"); int n=checkint(L,base,nargs,1,"rshift");
    RET(0,mknum((double)(uint32_t)(n<=-32||n>=32?0:(n>=0? a>>n : a<<(-n))))); return 1; }
LFN(f_b_arshift){ UNUSED_SELF;
    uint32_t a=checku32(L,base,nargs,0,"arshift"); int n=checkint(L,base,nargs,1,"arshift");
    if(n==0){ RET(0,mknum((double)a)); return 1; }
    if(n<0){ int m=-n; RET(0,mknum((double)(uint32_t)(m>=32?0:a<<m))); return 1; }
    if(n>=32){ RET(0,mknum((double)(uint32_t)((a&0x80000000u)?0xFFFFFFFFu:0u))); return 1; }
    uint32_t r=a>>n;
    if(a&0x80000000u) r|=(uint32_t)(0xFFFFFFFFu<<(32-n));
    RET(0,mknum((double)r)); return 1; }
LFN(f_b_btest){ UNUSED_SELF;
    uint32_t r=0xFFFFFFFFu;
    for(int i=0;i<nargs;i++) r&=checku32(L,base,nargs,i,"btest");
    RET(0,mkbool(r!=0)); return 1; }
LFN(f_b_bswap){ UNUSED_SELF;
    uint32_t a=checku32(L,base,nargs,0,"bswap");
    a=((a&0xFFu)<<24)|((a&0xFF00u)<<8)|((a>>8)&0xFF00u)|((a>>24)&0xFFu);
    RET(0,mknum((double)a)); return 1; }
LFN(f_b_extract){ UNUSED_SELF;
    uint32_t a=checku32(L,base,nargs,0,"extract");
    int f=checkint(L,base,nargs,1,"extract");
    int w=nargs>=3?checkint(L,base,nargs,2,"extract"):1;
    if(f<0||w<1||f>31||w>32||f>32-w) luc_error("bit32.extract: field out of range");
    uint32_t mask = (w==32)?0xFFFFFFFFu:((1u<<w)-1u);
    RET(0,mknum((double)((a>>f)&mask))); return 1; }
LFN(f_b_replace){ UNUSED_SELF;
    uint32_t a=checku32(L,base,nargs,0,"replace");
    uint32_t v=checku32(L,base,nargs,1,"replace");
    int f=checkint(L,base,nargs,2,"replace");
    int w=nargs>=4?checkint(L,base,nargs,3,"replace"):1;
    if(f<0||w<1||f>31||w>32||f>32-w) luc_error("bit32.replace: field out of range");
    uint32_t mask=((w==32)?0xFFFFFFFFu:((1u<<w)-1u))<<f;
    RET(0,mknum((double)((a&~mask)|((v<<f)&mask)))); return 1; }
LFN(f_m_tointeger){ UNUSED_SELF;
    Value v=AR(0);
    if(v.t==LT_NUM && v.u.n==floor(v.u.n) && fabs(v.u.n)<=9007199254740992.0)
        RET(0,v);
    else RET(0,NIL);
    return 1;
}
LFN(f_m_type){ UNUSED_SELF;
    Value v=AR(0);
    if(v.t!=LT_NUM){ RET(0,NIL); return 1; }
    RET(0,cstrv((v.u.n==floor(v.u.n)&&fabs(v.u.n)<=9007199254740992.0)?"integer":"float"));
    return 1;
}

void lucL_open_math(void){
    rngstate ^= (uint64_t)time(NULL)*2654435761u | 1ULL;   /* seed once */
    nums_rngstate ^= ((uint64_t)time(NULL)*0x9E3779B97F4A7C15ULL) | 1ULL;
    Table *m=newlib("math");
    reg(m,"floor",f_m_floor); reg(m,"ceil",f_m_ceil);  reg(m,"sqrt",f_m_sqrt);
    reg(m,"abs",f_m_abs);     reg(m,"sin",f_m_sin);    reg(m,"cos",f_m_cos);
    reg(m,"tan",f_m_tan);     reg(m,"asin",f_m_asin);  reg(m,"acos",f_m_acos);
    reg(m,"atan",f_m_atan);   reg(m,"exp",f_m_exp);    reg(m,"log",f_m_log);
    reg(m,"atan2",f_m_atan2);
    reg(m,"sinh",f_m_sinh); reg(m,"cosh",f_m_cosh); reg(m,"tanh",f_m_tanh);
    reg(m,"asinh",f_m_asinh); reg(m,"acosh",f_m_acosh); reg(m,"atanh",f_m_atanh);
    reg_math_case(m,"toRadians",f_m_radians); reg_math_case(m,"toDegrees",f_m_degrees);
    reg(m,"pow",f_m_pow);     reg(m,"fmod",f_m_fmod);  reg(m,"modf",f_m_modf);
    reg(m,"max",f_m_max);     reg(m,"min",f_m_min);
    reg(m,"mean",f_m_mean); reg(m,"median",f_m_median); reg(m,"mode",f_m_mode);
    reg(m,"sum",f_m_sum); reg(m,"prod",f_m_prod);
    reg(m,"variance",f_m_variance); reg_math_case(m,"stdDev",f_m_stddev);
    reg(m,"percentile",f_m_percentile); reg(m,"quantile",f_m_quantile);
    reg(m,"correlation",f_m_correlation); reg(m,"covariance",f_m_covariance);
    reg_math_case(m,"averageWeighted",f_m_average_weighted); reg(m,"histogram",f_m_histogram);
    reg(m,"random",f_m_random); reg(m,"randomseed",f_m_randomseed);
    reg(m,"karatsuba",f_m_karatsuba);
    reg(m,"bigpow",f_m_bigpow);
    reg(m,"factorial",f_m_factorial);
    reg(m,"round",f_m_round); reg(m,"clog",f_m_clog);
    reg(m,"cbrt",f_m_cbrt); reg(m,"exp2",f_m_exp2); reg(m,"log2",f_m_log2);
    reg(m,"trunc",f_m_trunc); reg(m,"sign",f_m_sign); reg(m,"hypot",f_m_hypot);
    reg(m,"gcd",f_m_gcd); reg(m,"lcm",f_m_lcm);
    reg(m,"length",f_m_length);
    reg(m,"ceiling",f_m_ceil); reg(m,"letter",f_m_letter);
    tab_set(m,cstrv("pi"),mknum(3.14159265358979323846));
    tab_set(m,cstrv("huge"),mknum(HUGE_VAL));
    reg(m,"tointeger",f_m_tointeger); reg(m,"type",f_m_type);
    tab_set(m,cstrv("maxinteger"),mknum(9007199254740992.0));
    tab_set(m,cstrv("mininteger"),mknum(-9007199254740992.0));
/* nums keeps math and its independent random API under one importable namespace. */
    Table *r=tab_new(0);
    reg_nums_random(r,"Random",f_nums_random);
    reg_nums_random(r,"RandomInt",f_nums_randomint);
    reg_nums_random(r,"Uniform",f_nums_uniform);
    reg_nums_random(r,"Choice",f_nums_choice);
    reg_nums_random(r,"Shuffle",f_nums_shuffle);
    reg_nums_random(r,"Permutation",f_nums_permutation);
    reg_nums_random(r,"Seed",f_nums_seed);
    reg_nums_random(r,"Normal",f_nums_normal);
    reg_nums_random(r,"Binomial",f_nums_binomial);
    reg_nums_random(r,"Poisson",f_nums_poisson);
    reg_nums_random(r,"Exponential",f_nums_exponential);
    reg_nums_random(r,"Gaussian",f_nums_gaussian);
    reg_nums_random(r,"RandomBytes",f_nums_randombytes);
    luc_nums_open(m,r);
/* bit32 */
    Table *b=newlib("bit32");
    reg(b,"band",f_b_band);   reg(b,"bor",f_b_bor);     reg(b,"bxor",f_b_bxor);
    reg(b,"bnot",f_b_bnot);   reg(b,"lshift",f_b_lshift);reg(b,"rshift",f_b_rshift);
    reg(b,"arshift",f_b_arshift); reg(b,"btest",f_b_btest);
    reg(b,"bswap",f_b_bswap); reg(b,"extract",f_b_extract); reg(b,"replace",f_b_replace);
}


/* luc_lib_os.c */
/* os lib */
/* os */
#if defined(_WIN32)
#  include <windows.h>
#else
#  include <sys/ioctl.h>
#  include <unistd.h>
#endif
LFN(f_os_clock){ UNUSED_SELF; (void)base;(void)nargs;
    RET(0,mknum((double)clock()/(double)CLOCKS_PER_SEC)); return 1; }
/* os.now(): wall-clock seconds from a monotonic clock. os.clock() is CPU time on Linux/macOS
   (it stands still while a script sleeps) but wall time on Windows; use os.now() to measure
   waiting, timeouts and timers the same way everywhere. */
LFN(f_os_now){ UNUSED_SELF; (void)base;(void)nargs;
#if defined(_WIN32)
    LARGE_INTEGER fq,cn;
    QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&cn);
    RET(0,mknum((double)cn.QuadPart/(double)fq.QuadPart));
#else
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts);
    RET(0,mknum((double)ts.tv_sec+(double)ts.tv_nsec/1e9));
#endif
    return 1; }
LFN(f_os_time){ UNUSED_SELF; (void)base;(void)nargs;
    RET(0,mknum((double)time(NULL))); return 1; }
LFN(f_os_difftime){ UNUSED_SELF;
    double t2=checknum(L,base,nargs,0,"difftime");
    double t1=nargs>=2?checknum(L,base,nargs,1,"difftime"):0;
    RET(0,mknum(t2-t1)); return 1; }
LFN(f_os_date){ UNUSED_SELF;
    const char *fmt = nargs>=1? checkstr(L,base,nargs,0,"date")->s : "%c";
    time_t t = nargs>=2? (time_t)checknum(L,base,nargs,1,"date") : time(NULL);
    if(*fmt=='!'||*fmt=='*') fmt++;
    char buf[256];
    struct tm *tmv=localtime(&t);
    if(!tmv || strftime(buf,sizeof buf,fmt,tmv)==0) buf[0]=0;
    RET(0,cstrv(buf)); return 1;
}
LFN(f_os_exit){ UNUSED_SELF;
    int c = 0;
    if(nargs>=1){
        Value v=AR(0);
        c = (v.t==LT_BOOL)? (v.u.b?0:1) : checkint(L,base,nargs,0,"exit");
    }
    fflush(stdout); fflush(stderr);
    exit(c);
    return 0;
}
LFN(f_os_getenv){ UNUSED_SELF;
    const char *e=getenv(checkstr(L,base,nargs,0,"getenv")->s);
    if(e) RET(0,cstrv(e)); else RET(0,NIL);
    return 1;
}
LFN(f_os_remove){ UNUSED_SELF;
    Str *p=checkstr(L,base,nargs,0,"remove");
    if(remove(p->s)==0){ RET(0,mkbool(1)); return 1; }
    RET(0,NIL); RET(1,cstrv("could not remove file")); return 2;
}
LFN(f_os_rename){ UNUSED_SELF;
    Str *a=checkstr(L,base,nargs,0,"rename"), *b=checkstr(L,base,nargs,1,"rename");
    if(rename(a->s,b->s)==0){ RET(0,mkbool(1)); return 1; }
    RET(0,NIL); RET(1,cstrv("could not rename file")); return 2;
}
/* os.args(): every command-line word, [luc exe, script, args...] (0-based list) */
LFN(f_os_args){ UNUSED_SELF;
    Table *t=tab_new(1);
    for(int i=0;i<luc_argc;i++) list_push(t,cstrv(luc_argv[i]));
    RET(0,mkobj(LT_LIST,t)); return 1;
}
/* os.exe(): full path of the running luc binary (nil if unknown) */
LFN(f_os_exe){ UNUSED_SELF;
    char buf[4096];
#if defined(_WIN32)
    DWORD n=GetModuleFileNameA(NULL,buf,(DWORD)sizeof buf);
    if(n>0 && n<sizeof buf){ RET(0,strv(buf,(int)n)); return 1; }
#else
    ssize_t n=readlink("/proc/self/exe",buf,sizeof buf-1);
    if(n>0){ RET(0,strv(buf,(int)n)); return 1; }
#endif
    if(luc_argc>0 && luc_argv[0]){ RET(0,cstrv(luc_argv[0])); return 1; }
    RET(0,NIL); return 1;
}
LFN(f_os_sleep){ UNUSED_SELF;
    luc_sleep(checknum(L,base,nargs,0,"sleep")); return 0;
}
LFN(f_os_execute){ UNUSED_SELF;
    if(nargs==0){ RET(0,mkbool(system(NULL)!=0)); return 1; }
    int rc=system(checkstr(L,base,nargs,0,"execute")->s);
    RET(0,mkbool(rc==0)); RET(1,cstrv("exit")); RET(2,mknum((double)rc));
    return 3;
}
LFN(f_os_termwidth){ UNUSED_SELF; (void)base;(void)nargs;
    int cols=80;
#if defined(_WIN32)
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    HANDLE h=GetStdHandle(STD_OUTPUT_HANDLE);
    if(h && h!=INVALID_HANDLE_VALUE && GetConsoleScreenBufferInfo(h,&csbi))
        cols=(int)(csbi.srWindow.Right-csbi.srWindow.Left+1);
#else
    struct winsize ws;
    if(ioctl(1,TIOCGWINSZ,&ws)==0 && ws.ws_col>0) cols=ws.ws_col;
#endif
    RET(0,mknum((double)cols)); return 1;
}
void lucL_open_os(void){
    Table *o=newlib("os");
    reg(o,"clock",f_os_clock); reg(o,"now",f_os_now); reg(o,"time",f_os_time);  reg(o,"date",f_os_date);
    reg(o,"difftime",f_os_difftime);
    reg(o,"termwidth",f_os_termwidth);
    reg(o,"exit",f_os_exit);   reg(o,"getenv",f_os_getenv);
    reg(o,"remove",f_os_remove);reg(o,"rename",f_os_rename);
    reg(o,"sleep",f_os_sleep);
    reg(o,"args",f_os_args);  reg(o,"exe",f_os_exe);
    reg(o,"execute",f_os_execute);
}


/* luc_lib_string.c */
/* string lib + patterns */
/* string */
static int posrelat(int pos,int len){
    if(pos>=0) return pos;
    if(pos<-len) return 0;          /* (no -pos: overflows for INT_MIN) */
    return len+pos+1;
}
LFN(f_str_len){ UNUSED_SELF; RET(0,mknum((double)checkstr(L,base,nargs,0,"len")->len)); return 1; }
LFN(f_str_sub){ UNUSED_SELF;
    Str *s=checkstr(L,base,nargs,0,"sub");
    int i=posrelat(nargs>=2?checkint(L,base,nargs,1,"sub"):1,s->len);
    int j=posrelat(nargs>=3?checkint(L,base,nargs,2,"sub"):-1,s->len);
    if(i<1) i=1;
    if(j>s->len) j=s->len;
    if(i>j){ RET(0,cstrv("")); return 1; }
    RET(0,strv(s->s+i-1,j-i+1)); return 1;
}
LFN(f_str_upper){ UNUSED_SELF;
    Str *s=checkstr(L,base,nargs,0,"upper");
    char *b=(char*)lmalloc((size_t)s->len+1);
    for(int i=0;i<s->len;i++) b[i]=(char)toupper((unsigned char)s->s[i]);
    RET(0,strv(b,s->len)); free(b); return 1;
}
LFN(f_str_lower){ UNUSED_SELF;
    Str *s=checkstr(L,base,nargs,0,"lower");
    char *b=(char*)lmalloc((size_t)s->len+1);
    for(int i=0;i<s->len;i++) b[i]=(char)tolower((unsigned char)s->s[i]);
    RET(0,strv(b,s->len)); free(b); return 1;
}
LFN(f_str_rep){ UNUSED_SELF;
    Str *s=checkstr(L,base,nargs,0,"rep");
    int n=checkint(L,base,nargs,1,"rep");
    Str *sep = nargs>=3? checkstr(L,base,nargs,2,"rep") : NULL;
    if(n<=0){ RET(0,cstrv("")); return 1; }
    int sl=sep?sep->len:0;
    size_t total=(size_t)s->len*(size_t)n+(size_t)sl*(size_t)(n-1);
    char *b=(char*)lmalloc(total+1); size_t o=0;
    for(int i=0;i<n;i++){
        if(i&&sl){ memcpy(b+o,sep->s,(size_t)sl); o+=(size_t)sl; }
        memcpy(b+o,s->s,(size_t)s->len); o+=(size_t)s->len;
    }
    RET(0,strv(b,(int)o)); free(b); return 1;
}
LFN(f_str_reverse){ UNUSED_SELF;
    Str *s=checkstr(L,base,nargs,0,"reverse");
    char *b=(char*)lmalloc((size_t)s->len+1);
    for(int i=0;i<s->len;i++) b[i]=s->s[s->len-1-i];
    RET(0,strv(b,s->len)); free(b); return 1;
}
LFN(f_str_byte){ UNUSED_SELF;
    Str *s=checkstr(L,base,nargs,0,"byte");
    int i=posrelat(nargs>=2?checkint(L,base,nargs,1,"byte"):1,s->len);
    int j=posrelat(nargs>=3?checkint(L,base,nargs,2,"byte"):i,s->len);
    if(i<1)i=1;
    if(j>s->len)j=s->len;
    int n=0;
    for(int x=i;x<=j;x++){ RET(n,mknum((double)(unsigned char)s->s[x-1])); n++; }  /* RET uses n twice */
    return n;
}
LFN(f_str_char){ UNUSED_SELF;
    char *b=(char*)lmalloc((size_t)nargs+1);
    for(int i=0;i<nargs;i++) b[i]=(char)(int)checknum(L,base,nargs,i,"char");
    RET(0,strv(b,nargs)); free(b); return 1;
}
LFN(f_str_format){ UNUSED_SELF;
    Str *f=checkstr(L,base,nargs,0,"format");
    size_t cap=256,len=0; char *out=(char*)lmalloc(cap);
    #define OUTC(c) do{ if(len+2>cap){cap*=2;out=(char*)lrealloc(out,cap);} out[len++]=(char)(c);}while(0)
    #define OUTS(p,n) do{ size_t _n=(size_t)(n); if(len+_n+1>cap){while(len+_n+1>cap)cap*=2;out=(char*)lrealloc(out,cap);} memcpy(out+len,(p),_n); len+=_n;}while(0)
    int argi=1;
    for(int i=0;i<f->len;i++){
        char c=f->s[i];
        if(c!='%'){ OUTC(c); continue; }
        i++;
        if(i>=f->len) break;
        if(f->s[i]=='%'){ OUTC('%'); continue; }
        char spec[32]; int sn=0; spec[sn++]='%';
        while(i<f->len && strchr("-+ #0",f->s[i]) && sn<20) spec[sn++]=f->s[i++];
        while(i<f->len && isdigit((unsigned char)f->s[i]) && sn<24) spec[sn++]=f->s[i++];
        if(i<f->len && f->s[i]=='.'){ spec[sn++]=f->s[i++];
            while(i<f->len && isdigit((unsigned char)f->s[i]) && sn<28) spec[sn++]=f->s[i++]; }
        char conv= i<f->len? f->s[i] : 's';
        char tmp[512];
        switch(conv){
            case 'd': case 'i': {
                spec[sn++]='l'; spec[sn++]='l'; spec[sn++]='d'; spec[sn]=0;
                snprintf(tmp,sizeof tmp,spec,(long long)checknum(L,base,nargs,argi++,"format"));
                OUTS(tmp,strlen(tmp)); break; }
            case 'u': case 'x': case 'X': case 'o': case 'c': {
                spec[sn++]='l'; spec[sn++]='l'; spec[sn++]= conv=='c'?'d':conv;
                if(conv=='c'){ sn-=3; spec[sn++]='c'; }
                spec[sn]=0;
                long long iv=(long long)checknum(L,base,nargs,argi++,"format");
                if(conv=='c') snprintf(tmp,sizeof tmp,spec,(int)iv);
                else snprintf(tmp,sizeof tmp,spec,iv);
                OUTS(tmp,strlen(tmp)); break; }
            case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': {
                spec[sn++]=conv; spec[sn]=0;
                snprintf(tmp,sizeof tmp,spec,checknum(L,base,nargs,argi++,"format"));
                OUTS(tmp,strlen(tmp)); break; }
            case 'q': {
                Str *s=tostr(AR(argi++));
                OUTC('"');
                for(int x=0;x<s->len;x++){
                    char ch=s->s[x];
                    if(ch=='"'||ch=='\\'){ OUTC('\\'); OUTC(ch); }
                    else if(ch=='\n'){ OUTC('\\'); OUTC('n'); }
                    else if(ch=='\r'){ OUTC('\\'); OUTC('r'); }
                    else if(ch==0){ OUTC('\\'); OUTC('0'); }
                    else OUTC(ch);
                }
                OUTC('"'); break; }
            case 's': default: {
                Str *s=tostr(AR(argi++));
                spec[sn++]='s'; spec[sn]=0;
                if(sn>2 && s->len<400){ snprintf(tmp,sizeof tmp,spec,s->s); OUTS(tmp,strlen(tmp)); }
                else OUTS(s->s,s->len);
                break; }
        }
    }
    RET(0,strv(out,(int)len)); free(out);
    #undef OUTC
    #undef OUTS
    return 1;
}
/* extensions */
LFN(f_str_split){ UNUSED_SELF;
    Str *s=checkstr(L,base,nargs,0,"split");
    Str *sep = nargs>=2? checkstr(L,base,nargs,1,"split") : NULL;
    Table *l=tab_new(1);
    Value lv=mkobj(LT_LIST,l);
    RET(0,lv);                                   /* root now */
    if(!sep || sep->len==0){
        for(int i=0;i<s->len;i++) list_push(l,strv(s->s+i,1));
        return 1;
    }
    int start=0;
    for(int i=0;i+sep->len<=s->len;){
        if(memcmp(s->s+i,sep->s,(size_t)sep->len)==0){
            list_push(l,strv(s->s+start,i-start));
            i+=sep->len; start=i;
        } else i++;
    }
    list_push(l,strv(s->s+start,s->len-start));
    return 1;
}
LFN(f_str_trim){ UNUSED_SELF;
    Str *s=checkstr(L,base,nargs,0,"trim");
    int i=0,j=s->len-1;
    while(i<=j && isspace((unsigned char)s->s[i])) i++;
    while(j>=i && isspace((unsigned char)s->s[j])) j--;
    RET(0,strv(s->s+i,j-i+1)); return 1;
}
LFN(f_str_startswith){ UNUSED_SELF;
    Str *s=checkstr(L,base,nargs,0,"startswith"), *p=checkstr(L,base,nargs,1,"startswith");
    RET(0,mkbool(p->len<=s->len && memcmp(s->s,p->s,(size_t)p->len)==0)); return 1;
}
LFN(f_str_endswith){ UNUSED_SELF;
    Str *s=checkstr(L,base,nargs,0,"endswith"), *p=checkstr(L,base,nargs,1,"endswith");
    RET(0,mkbool(p->len<=s->len && memcmp(s->s+s->len-p->len,p->s,(size_t)p->len)==0)); return 1;
}
LFN(f_str_contains){ UNUSED_SELF;
    Str *s=checkstr(L,base,nargs,0,"contains");
    RET(0,mkbool(vm_in(AR(1),mkobj(LT_STR,s)))); return 1;
}
LFN(f_str_tohex){ UNUSED_SELF;
    Str *s=checkstr(L,base,nargs,0,"tohex");
    char *b=(char*)lmalloc((size_t)s->len*2+1);
    for(int i=0;i<s->len;i++){
        unsigned char c=(unsigned char)s->s[i];
        b[i*2]=HEXD[c>>4]; b[i*2+1]=HEXD[c&15];
    }
    RET(0,strv(b,s->len*2)); free(b); return 1;
}
LFN(f_str_fromhex){ UNUSED_SELF;
    Str *s=checkstr(L,base,nargs,0,"fromhex");
    if(s->len%2) luc_error("string.fromhex: hex string must have even length");
    char *b=(char*)lmalloc((size_t)s->len/2+1);
    for(int i=0;i<s->len;i+=2){
        int hi=hexval((unsigned char)s->s[i]), lo=hexval((unsigned char)s->s[i+1]);
        if(hi<0||lo<0){ free(b); luc_error("string.fromhex: invalid hex digit"); }
        b[i/2]=(char)((hi<<4)|lo);
    }
    RET(0,strv(b,s->len/2)); free(b); return 1;
}

/* pattern matching */
#define L_ESC '%'
#define MAXCAPT 32
typedef struct MatchState {
    const char *src_init,*src_end,*p_end;
    int level, depth;
    struct { const char *init; ptrdiff_t len; } capture[MAXCAPT];
} MatchState;
#define CAP_UNF (-1)
#define CAP_POS (-2)
static const char *do_match(MatchState *ms,const char *s,const char *p);

static const char *classend(MatchState *ms,const char *p){
    switch(*p++){
        case L_ESC:
            if(p==ms->p_end) luc_error("malformed pattern (ends with '%%')");
            return p+1;
        case '[':
            if(p<ms->p_end && *p=='^') p++;
            do{
                if(p==ms->p_end) luc_error("malformed pattern (missing ']')");
                if(*(p++)==L_ESC && p<ms->p_end) p++;
            }while(p>=ms->p_end || *p!=']');
            return p+1;
        default: return p;
    }
}
static int match_class(int c,int cl){
    int res;
    switch(tolower(cl)){
        case 'a': res=isalpha(c); break;  case 'c': res=iscntrl(c); break;
        case 'd': res=isdigit(c); break;  case 'l': res=islower(c); break;
        case 'p': res=ispunct(c); break;  case 's': res=isspace(c); break;
        case 'u': res=isupper(c); break;  case 'w': res=isalnum(c); break;
        case 'x': res=isxdigit(c); break;
        default: return cl==c;
    }
    if(isupper(cl)) res=!res;
    return res;
}
static int matchbracket(int c,const char *p,const char *ec){
    int sig=1;
    if(*(p+1)=='^'){ sig=0; p++; }
    while(++p<ec){
        if(*p==L_ESC){ p++; if(match_class(c,(unsigned char)*p)) return sig; }
        else if(*(p+1)=='-' && p+2<ec){
            p+=2;
            if((unsigned char)*(p-2)<=c && c<=(unsigned char)*p) return sig;
        } else if((unsigned char)*p==c) return sig;
    }
    return !sig;
}
static int singlematch(MatchState *ms,const char *s,const char *p,const char *ep){
    if(s>=ms->src_end) return 0;
    int c=(unsigned char)*s;
    switch(*p){
        case '.': return 1;
        case L_ESC: return match_class(c,(unsigned char)*(p+1));
        case '[': return matchbracket(c,p,ep-1);
        default: return (unsigned char)*p==c;
    }
}
static const char *max_expand(MatchState *ms,const char *s,const char *p,const char *ep){
    ptrdiff_t i=0;
    while(singlematch(ms,s+i,p,ep)) i++;
    while(i>=0){
        const char *r=do_match(ms,s+i,ep+1);
        if(r) return r;
        i--;
    }
    return NULL;
}
static const char *min_expand(MatchState *ms,const char *s,const char *p,const char *ep){
    for(;;){
        const char *r=do_match(ms,s,ep+1);
        if(r) return r;
        if(singlematch(ms,s,p,ep)) s++;
        else return NULL;
    }
}
static const char *start_capture(MatchState *ms,const char *s,const char *p,int what){
    int l=ms->level;
    if(l>=MAXCAPT) luc_error("too many captures");
    ms->capture[l].len=what; ms->capture[l].init=s;
    ms->level=l+1;
    const char *r=do_match(ms,s,p);
    if(!r) ms->level--;
    return r;
}
static const char *end_capture(MatchState *ms,const char *s,const char *p){
    int l=-1;
    for(int i=ms->level-1;i>=0;i--) if(ms->capture[i].len==CAP_UNF){ l=i; break; }
    if(l<0) luc_error("invalid pattern capture");
    ms->capture[l].len=s-ms->capture[l].init;
    const char *r=do_match(ms,s,p);
    if(!r) ms->capture[l].len=CAP_UNF;
    return r;
}
static const char *match_capture(MatchState *ms,const char *s,int ll){
    ll-='1';
    if(ll<0||ll>=ms->level||ms->capture[ll].len==CAP_UNF) luc_error("invalid capture index");
    ptrdiff_t len=ms->capture[ll].len;
    if((ms->src_end-s)>=len && memcmp(ms->capture[ll].init,s,(size_t)len)==0) return s+len;
    return NULL;
}
static const char *match_balance(MatchState *ms,const char *s,const char *p){
    if(p+1>=ms->p_end) luc_error("malformed pattern (missing arguments to '%%b')");
    if(s>=ms->src_end || *s!=*p) return NULL;
    {
        int b=*p, e=*(p+1), cont=1;
        while(++s<ms->src_end){
            if(*s==e){ if(--cont==0) return s+1; }
            else if(*s==b) cont++;
        }
    }
    return NULL;
}
static const char *do_match(MatchState *ms,const char *s,const char *p){
    if(ms->depth++ > 200){ ms->depth--; luc_error("pattern too complex"); }
    while(p!=ms->p_end){
        switch(*p){
            case '(':
                ms->depth--;
                return (*(p+1)==')')? start_capture(ms,s,p+2,CAP_POS)
                                    : start_capture(ms,s,p+1,CAP_UNF);
            case ')': ms->depth--; return end_capture(ms,s,p+1);
            case '$':
                if(p+1==ms->p_end){ ms->depth--; return (s==ms->src_end)?s:NULL; }
                goto dflt;
            case L_ESC:
                if(isdigit((unsigned char)*(p+1))){
                    s=match_capture(ms,s,(unsigned char)*(p+1));
                    if(!s){ ms->depth--; return NULL; }
                    p+=2; continue;
                }
                if(*(p+1)=='b'){            /* %bxy: balanced pair, e.g. %b() */
                    s=match_balance(ms,s,p+2);
                    if(!s){ ms->depth--; return NULL; }
                    p+=4; continue;
                }
                if(*(p+1)=='f'){            /* %f[set]: frontier */
                    const char *ep; int prev,cur;
                    p+=2;
                    if(p>=ms->p_end || *p!='[') luc_error("missing '[' after '%%f' in pattern");
                    ep=classend(ms,p);
                    prev=(s==ms->src_init)?0:(unsigned char)*(s-1);
                    cur=(s<ms->src_end)?(unsigned char)*s:0;
                    if(!matchbracket(prev,p,ep-1) && matchbracket(cur,p,ep-1)){ p=ep; continue; }
                    ms->depth--; return NULL;
                }
                goto dflt;
            default: dflt: {
                const char *ep=classend(ms,p);
                if(!singlematch(ms,s,p,ep)){
                    if(ep<ms->p_end && (*ep=='*'||*ep=='?'||*ep=='-')){ p=ep+1; continue; }
                    ms->depth--; return NULL;
                }
                if(ep<ms->p_end){
                    switch(*ep){
                        case '?': {
                            const char *r=do_match(ms,s+1,ep+1);
                            if(r){ ms->depth--; return r; }
                            p=ep+1; continue; }
                        case '+': ms->depth--; return max_expand(ms,s+1,p,ep);
                        case '*': ms->depth--; return max_expand(ms,s,p,ep);
                        case '-': ms->depth--; return min_expand(ms,s,p,ep);
                    }
                }
                s++; p=ep; continue; }
        }
    }
    ms->depth--;
    return s;
}
/* a match that ends inside "(..." leaves a capture open: Lua reports it, we must not copy it */
static void captures_closed(MatchState *ms){
    for(int i=0;i<ms->level;i++)
        if(ms->capture[i].len==CAP_UNF) luc_error("malformed pattern (unfinished capture)");
}
static int push_captures(LucState *L,int base,MatchState *ms,const char *s,const char *e,int slot){
    int n = (ms->level==0 && s)? 1 : ms->level;
    captures_closed(ms);
    for(int i=0;i<n;i++){
        if(ms->level==0) RET(slot+i,strv(s,(int)(e-s)));
        else if(ms->capture[i].len==CAP_POS)
            RET(slot+i,mknum((double)(ms->capture[i].init-ms->src_init+1)));
        else RET(slot+i,strv(ms->capture[i].init,(int)ms->capture[i].len));
    }
    return n;
}
static int str_find_aux(LucState *L,int base,int nargs,int find){
    Str *s=checkstr(L,base,nargs,0,find?"find":"match");
    Str *p=checkstr(L,base,nargs,1,find?"find":"match");
    int init=posrelat(nargs>=3?checkint(L,base,nargs,2,"find"):1,s->len);
    if(init<1) init=1;
    if(init>s->len+1){ RET(0,NIL); return 1; }
    int plain = nargs>=4 && truthy(AR(3));
    if(find && (plain || !strpbrk(p->s,"^$*+?.([%-"))){
        for(const char *s1=s->s+init-1; s1+p->len<=s->s+s->len; s1++){
            if(memcmp(s1,p->s,(size_t)p->len)==0){
                RET(0,mknum((double)(s1-s->s+1)));
                RET(1,mknum((double)(s1-s->s+p->len)));
                return 2;
            }
        }
        RET(0,NIL); return 1;
    }
    MatchState ms; ms.src_init=s->s; ms.src_end=s->s+s->len;
    ms.p_end=p->s+p->len; ms.level=0; ms.depth=0;
    const char *pp=p->s;
    int anchor=(*pp=='^'); if(anchor) pp++;
    const char *s1=s->s+init-1;
    do{
        ms.level=0; ms.depth=0;
        const char *res=do_match(&ms,s1,pp);
        if(res){
            if(find){
                RET(0,mknum((double)(s1-s->s+1)));
                RET(1,mknum((double)(res-s->s)));
                return 2+push_captures(L,base,&ms,NULL,NULL,2);
            }
            return push_captures(L,base,&ms,s1,res,0);
        }
    }while(s1++ < ms.src_end && !anchor);
    RET(0,NIL); return 1;
}
LFN(f_str_find){ UNUSED_SELF; return str_find_aux(L,base,nargs,1); }
LFN(f_str_match){ UNUSED_SELF; return str_find_aux(L,base,nargs,0); }
LFN(f_gmatch_iter){
    Str *s=AS_STR(self->up[0]), *p=AS_STR(self->up[1]);
    int pos=(int)self->up[2].u.n;
    MatchState ms; ms.src_init=s->s; ms.src_end=s->s+s->len;
    ms.p_end=p->s+p->len;
    for(const char *s1=s->s+pos; s1<=ms.src_end; s1++){
        ms.level=0; ms.depth=0;
        const char *e=do_match(&ms,s1,p->s);
        if(e){
            int newpos=(int)(e-s->s);
            if(e==s1) newpos++;
            self->up[2]=mknum((double)newpos);
            return push_captures(L,base,&ms,s1,e,0);
        }
    }
    RET(0,NIL); return 1;
}
LFN(f_str_gmatch){ UNUSED_SELF;
    Str *s=checkstr(L,base,nargs,0,"gmatch"), *p=checkstr(L,base,nargs,1,"gmatch");
    CFunc *c=cfunc_new(f_gmatch_iter,"gmatch",3);
    c->up[0]=mkobj(LT_STR,s); c->up[1]=mkobj(LT_STR,p); c->up[2]=mknum(0);
    RET(0,mkobj(LT_CFUNC,c));
    return 1;
}
LFN(f_str_gsub){ UNUSED_SELF;
    Str *s=checkstr(L,base,nargs,0,"gsub"), *p=checkstr(L,base,nargs,1,"gsub");
    Value repl=AR(2);
    int maxn = nargs>=4? checkint(L,base,nargs,3,"gsub") : -1;
    size_t cap=(size_t)s->len+32,len=0; char *out=(char*)lmalloc(cap);
    #define OUTS(ptr,n) do{ size_t _n=(size_t)(n); if(len+_n+1>cap){while(len+_n+1>cap)cap*=2;out=(char*)lrealloc(out,cap);} memcpy(out+len,(ptr),_n); len+=_n;}while(0)
    MatchState ms; ms.src_init=s->s; ms.src_end=s->s+s->len; ms.p_end=p->s+p->len;
    const char *pp=p->s;
    int anchor=(*pp=='^'); if(anchor) pp++;
    const char *s1=s->s; int count=0;
    int scratch=base+nargs+2;
    while(maxn<0 || count<maxn){
        ms.level=0; ms.depth=0;
        const char *e=do_match(&ms,s1,pp);
        if(e){
            captures_closed(&ms);
            count++;
/* build replacement */
            if(repl.t==LT_STR||repl.t==LT_NUM){
                Str *r=tostr(repl);
                for(int i=0;i<r->len;i++){
                    if(r->s[i]==L_ESC && i+1<r->len){
                        i++;
                        if(r->s[i]=='0'){ OUTS(s1,e-s1); }
                        else if(isdigit((unsigned char)r->s[i])){
                            int idx=r->s[i]-'1';
                            if(ms.level==0 && idx==0){ OUTS(s1,e-s1); }
                            else if(idx>=0&&idx<ms.level){
                                if(ms.capture[idx].len==CAP_POS){
                                    char nb[32];
                                    snprintf(nb,sizeof nb,"%d",(int)(ms.capture[idx].init-s->s+1));
                                    OUTS(nb,strlen(nb));
                                } else OUTS(ms.capture[idx].init,ms.capture[idx].len);
                            }
                        } else { OUTS(&r->s[i],1); }
                    } else OUTS(&r->s[i],1);
                }
            } else if(repl.t==LT_TABLE||repl.t==LT_LIST){
                ensure_stack(L,scratch+8);
                int n=push_captures(L,scratch,&ms,s1,e,0);
                Value v=tab_get(AS_TAB(repl),L->stack[scratch]);
                (void)n;
                if(truthy(v)){ Str *r=tostr(v); OUTS(r->s,r->len); }
                else OUTS(s1,e-s1);
            } else if(repl.t==LT_FUNC||repl.t==LT_CFUNC){
                ensure_stack(L,scratch+MAXCAPT+8);
                L->stack[scratch]=repl;
                int n=push_captures(L,scratch+1,&ms,s1,e,0);
                int nr=vm_call(L,scratch,n,1);
                (void)nr;
                Value v=L->stack[scratch];
                if(truthy(v)){ Str *r=tostr(v); OUTS(r->s,r->len); }
                else OUTS(s1,e-s1);
            } else luc_error("bad argument #3 to 'gsub' (string/table/function expected)");
        }
        if(e && e>s1) s1=e;
        else if(s1<ms.src_end){ OUTS(s1,1); s1++; }
        else break;
        if(anchor) break;
    }
    if(s1<=ms.src_end) OUTS(s1,ms.src_end-s1);
    RET(0,strv(out,(int)len));
    RET(1,mknum((double)count));
    free(out);
    #undef OUTS
    return 2;
}

void lucL_open_string(void){
    Table *s=newlib("string"); V.stringlib=s;
    reg(s,"len",f_str_len);        reg(s,"sub",f_str_sub);
    reg(s,"upper",f_str_upper);    reg(s,"lower",f_str_lower);
    reg(s,"rep",f_str_rep);        reg(s,"reverse",f_str_reverse);
    reg(s,"byte",f_str_byte);      reg(s,"char",f_str_char);
    reg(s,"format",f_str_format);  reg(s,"find",f_str_find);
    reg(s,"match",f_str_match);    reg(s,"gmatch",f_str_gmatch);
    reg(s,"gsub",f_str_gsub);
/* LUC extensions */
    reg(s,"split",f_str_split);          reg(s,"trim",f_str_trim);
    reg(s,"startswith",f_str_startswith);reg(s,"endswith",f_str_endswith);
    reg(s,"contains",f_str_contains);    reg(s,"tohex",f_str_tohex);
    reg(s,"fromhex",f_str_fromhex);
}


/* luc_lib_window.c */
/* window module (SDL2, -DLUC_WINDOW) */
#ifdef LUC_WINDOW
#  define SDL_MAIN_HANDLED
#  include <SDL2/SDL.h>
#  ifndef LUC_NO_TTF
#    include <SDL2/SDL_ttf.h>
#  endif
#  ifndef LUC_NO_IMAGE
#    include <SDL2/SDL_image.h>
#  endif
#  ifndef LUC_NO_MIXER
#    include <SDL2/SDL_mixer.h>
#  endif
/* Satellite DLLs bind at runtime; missing ones degrade gracefully. */
#ifdef _WIN32
#  include <windows.h>
#  include <shellapi.h>   /* ShellExecuteA fallback for open_url */
#  define W_LIB_H  HMODULE
#  define W_LIB_OPEN(n)  LoadLibraryA(n)
#  define W_LIB_SYM(h,n) GetProcAddress(h,n)
#else
#  include <dlfcn.h>
#  define W_LIB_H  void*
#  define W_LIB_OPEN(n)  dlopen(n,RTLD_NOW)
#  define W_LIB_SYM(h,n) dlsym(h,n)
#endif
#ifndef LUC_NO_TTF
typedef int (*w_TTF_Init_t)(void);
typedef TTF_Font TTF_Font_opaque;
typedef TTF_Font_opaque TTF_Font_w;
typedef TTF_Font_opaque* (*w_TTF_OpenFont_t)(const char*,int);
typedef void (*w_TTF_CloseFont_t)(TTF_Font_opaque*);
typedef SDL_Surface SDL_Surface_w;
typedef SDL_Color SDL_Color_w;
typedef SDL_Surface_w* (*w_TTF_RenderUTF8_Blended_t)(TTF_Font_opaque*,const char*,SDL_Color_w);
typedef int (*w_TTF_SizeUTF8_t)(TTF_Font_opaque*,const char*,int*,int*);
static W_LIB_H w_hTTF=NULL;
static w_TTF_Init_t pTTF_Init=NULL;
static w_TTF_OpenFont_t pTTF_OpenFont=NULL;
static w_TTF_CloseFont_t pTTF_CloseFont=NULL;
static w_TTF_RenderUTF8_Blended_t pTTF_RenderUTF8_Blended=NULL;
static w_TTF_SizeUTF8_t pTTF_SizeUTF8=NULL;
#endif
#ifndef LUC_NO_IMAGE
typedef SDL_Surface_w* (*w_IMG_Load_t)(const char*);

typedef int (*w_IMG_Init_t)(int);
typedef int (*w_IMG_SavePNG_t)(SDL_Surface_w*,const char*);
static W_LIB_H w_hIMG=NULL;
static w_IMG_Load_t pIMG_Load=NULL;

static w_IMG_Init_t pIMG_Init=NULL;
static w_IMG_SavePNG_t pIMG_SavePNG=NULL;
#endif
#ifndef LUC_NO_MIXER
typedef Mix_Chunk Mix_Chunk_opaque;
typedef Mix_Music Mix_Music_opaque;
typedef int (*w_Mix_Init_t)(int);
typedef int (*w_Mix_OpenAudio_t)(int,unsigned short,int,int);
typedef void (*w_Mix_CloseAudio_t)(void);
typedef Mix_Chunk_opaque* (*w_Mix_LoadWAV_t)(const char*);
typedef void (*w_Mix_FreeChunk_t)(Mix_Chunk_opaque*);
typedef int (*w_Mix_PlayChannel_t)(int,Mix_Chunk_opaque*,int);
typedef int (*w_Mix_Volume_t)(int,int);
typedef int (*w_Mix_HaltChannel_t)(int);
typedef int (*w_Mix_Pause_t)(int);
typedef int (*w_Mix_Resume_t)(int);
typedef Mix_Music_opaque* (*w_Mix_LoadMUS_t)(const char*);
typedef void (*w_Mix_FreeMusic_t)(Mix_Music_opaque*);
typedef int (*w_Mix_PlayMusic_t)(Mix_Music_opaque*,int);
typedef int (*w_Mix_HaltMusic_t)(void);
typedef int (*w_Mix_PauseMusic_t)(void);
typedef void (*w_Mix_ResumeMusic_t)(void);
typedef int (*w_Mix_VolumeMusic_t)(int);

static W_LIB_H w_hMIX=NULL;
static w_Mix_Init_t pMix_Init=NULL;
static w_Mix_OpenAudio_t pMix_OpenAudio=NULL;
static w_Mix_CloseAudio_t pMix_CloseAudio=NULL;
static w_Mix_LoadWAV_t pMix_LoadWAV=NULL;
static w_Mix_FreeChunk_t pMix_FreeChunk=NULL;
static w_Mix_PlayChannel_t pMix_PlayChannel=NULL;
static w_Mix_Volume_t pMix_Volume=NULL;
static w_Mix_HaltChannel_t pMix_HaltChannel=NULL;
static w_Mix_Pause_t pMix_Pause=NULL;
static w_Mix_Resume_t pMix_Resume=NULL;
static w_Mix_LoadMUS_t pMix_LoadMUS=NULL;
static w_Mix_FreeMusic_t pMix_FreeMusic=NULL;
static w_Mix_PlayMusic_t pMix_PlayMusic=NULL;
static w_Mix_HaltMusic_t pMix_HaltMusic=NULL;
static w_Mix_PauseMusic_t pMix_PauseMusic=NULL;
static w_Mix_ResumeMusic_t pMix_ResumeMusic=NULL;
static w_Mix_VolumeMusic_t pMix_VolumeMusic=NULL;

#endif
#define W_KEYS        SDL_NUM_SCANCODES
#define W_IMGCACHE    64
#define W_TXTCACHE    96
#define W_FONTSLOTS   12
#define W_SNDCACHE    32
#define W_MAXPOLY     256
#define W_TOUCHMAX    16
#define W_PADMAX      4
typedef struct { int active; long long touch; long long finger; float x, y; } WTouch;

typedef struct { char path[512]; SDL_Texture *tex; int w,h; unsigned age; } WImg;
#ifndef LUC_NO_MIXER
typedef struct { char path[512]; Mix_Chunk *chunk; unsigned age; } WSnd;
#endif
typedef struct { char txt[64]; int size; Uint32 col; SDL_Texture *tex;
                 int w,h; unsigned age; } WTxt;
#ifndef LUC_NO_TTF
typedef struct { int size; TTF_Font *f; unsigned age; } WFont;
#endif

static struct {
    SDL_Window   *win;
    SDL_Renderer *ren;
    int w,h;
    int running, started;
    Uint32 last_frame;
    int target_fps;
    double start_time, delta;
    Uint8 keys_prev[W_KEYS], keys_curr[W_KEYS];
    int mouse_x, mouse_y;
    Uint32 mouse_state, mouse_prev;
    int wheel_dy, wheel_dx;
    int vsync, fullscreen;
    unsigned clock;
    char textbuf[256]; int textlen;
    WTouch touch[W_TOUCHMAX];   /* active fingers (normalized 0..1 coords) */
    int touch_new, touch_lost;  /* edge flags, cleared per frame */
    SDL_Joystick *pads[W_PADMAX]; int npads, pad_ready, pad_seen;
    WImg img[W_IMGCACHE];
    WTxt txt[W_TXTCACHE];
    int has_ttf, has_img, has_mix;   /* optional DLLs present */
#ifndef LUC_NO_MIXER
    int mix_ok;
    WSnd snd[W_SNDCACHE];
    Mix_Music *music; char musicpath[512];
#endif
#ifndef LUC_NO_TTF
    int   ttf_ok;
    char  fontpath[512];
    int   fontsize;
    WFont fonts[W_FONTSLOTS];
#endif
} W;

/* 5x7 fallback font (ASCII 32..126) */
static const unsigned char W_FONT5x7[95][5] = {
{0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00},{0x00,0x07,0x00,0x07,0x00},
{0x14,0x7F,0x14,0x7F,0x14},{0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,0x08,0x64,0x62},
{0x36,0x49,0x55,0x22,0x50},{0x00,0x05,0x03,0x00,0x00},{0x00,0x1C,0x22,0x41,0x00},
{0x00,0x41,0x22,0x1C,0x00},{0x14,0x08,0x3E,0x08,0x14},{0x08,0x08,0x3E,0x08,0x08},
{0x00,0x50,0x30,0x00,0x00},{0x08,0x08,0x08,0x08,0x08},{0x00,0x60,0x60,0x00,0x00},
{0x20,0x10,0x08,0x04,0x02},{0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},
{0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},{0x18,0x14,0x12,0x7F,0x10},
{0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},
{0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1E},{0x00,0x36,0x36,0x00,0x00},
{0x00,0x56,0x36,0x00,0x00},{0x08,0x14,0x22,0x41,0x00},{0x14,0x14,0x14,0x14,0x14},
{0x00,0x41,0x22,0x14,0x08},{0x02,0x01,0x51,0x09,0x06},{0x32,0x49,0x79,0x41,0x3E},
{0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
{0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x09,0x01},
{0x3E,0x41,0x49,0x49,0x7A},{0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},
{0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},{0x7F,0x40,0x40,0x40,0x40},
{0x7F,0x02,0x0C,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
{0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},
{0x46,0x49,0x49,0x49,0x31},{0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},
{0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},{0x63,0x14,0x08,0x14,0x63},
{0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43},{0x00,0x7F,0x41,0x41,0x00},
{0x02,0x04,0x08,0x10,0x20},{0x00,0x41,0x41,0x7F,0x00},{0x04,0x02,0x01,0x02,0x04},
{0x40,0x40,0x40,0x40,0x40},{0x00,0x01,0x02,0x04,0x00},{0x20,0x54,0x54,0x54,0x78},
{0x7F,0x48,0x44,0x44,0x38},{0x38,0x44,0x44,0x44,0x20},{0x38,0x44,0x44,0x48,0x7F},
{0x38,0x54,0x54,0x54,0x18},{0x08,0x7E,0x09,0x01,0x02},{0x0C,0x52,0x52,0x52,0x3E},
{0x7F,0x08,0x04,0x04,0x78},{0x00,0x44,0x7D,0x40,0x00},{0x20,0x40,0x44,0x3D,0x00},
{0x7F,0x10,0x28,0x44,0x00},{0x00,0x41,0x7F,0x40,0x00},{0x7C,0x04,0x18,0x04,0x78},
{0x7C,0x08,0x04,0x04,0x78},{0x38,0x44,0x44,0x44,0x38},{0x7C,0x14,0x14,0x14,0x08},
{0x08,0x14,0x14,0x18,0x7C},{0x7C,0x08,0x04,0x04,0x08},{0x48,0x54,0x54,0x54,0x20},
{0x04,0x3F,0x44,0x40,0x20},{0x3C,0x40,0x40,0x20,0x7C},{0x1C,0x20,0x40,0x20,0x1C},
{0x3C,0x40,0x30,0x40,0x3C},{0x44,0x28,0x10,0x28,0x44},{0x0C,0x50,0x50,0x50,0x3C},
{0x44,0x64,0x54,0x4C,0x44},{0x00,0x08,0x36,0x41,0x00},{0x00,0x00,0x7F,0x00,0x00},
{0x00,0x41,0x36,0x08,0x00},{0x08,0x08,0x2A,0x1C,0x08}
};

/* helpers */
static void w_need(void){
    if(!W.started || !W.ren)
        luc_error("window: call window.start(title,w,h) first");
}

typedef struct { const char *name; Uint8 r,g,b,a; } WNamed;
static const WNamed W_COLORS[] = {
    {"black",0,0,0,255},          {"white",255,255,255,255},
    {"red",255,0,0,255},          {"green",0,200,60,255},
    {"lime",0,255,0,255},         {"blue",40,90,255,255},
    {"navy",0,0,128,255},         {"yellow",255,235,60,255},
    {"orange",255,150,0,255},     {"purple",160,60,220,255},
    {"magenta",255,0,255,255},    {"pink",255,120,190,255},
    {"gray",128,128,128,255},     {"grey",128,128,128,255},
    {"lightgray",200,200,200,255},{"darkgray",60,60,60,255},
    {"cyan",0,225,255,255},       {"teal",0,128,128,255},
    {"brown",139,90,43,255},      {"gold",255,205,0,255},
    {"silver",192,192,192,255},   {"maroon",128,0,0,255},
    {"olive",128,128,0,255},      {"transparent",0,0,0,0},
    {NULL,0,0,0,0}
};

static int w_hex2(const char *s){
    int a=hexval((unsigned char)s[0]), b=hexval((unsigned char)s[1]);
    if(a<0||b<0) return -1;
    return a*16+b;
}
static SDL_Color w_color(Value v){
    SDL_Color c; c.r=255; c.g=255; c.b=255; c.a=255;
    if(v.t==LT_NIL) return c;
    if(v.t==LT_NUM){
        unsigned long u=(unsigned long)(long long)v.u.n;
        c.r=(Uint8)((u>>16)&255); c.g=(Uint8)((u>>8)&255); c.b=(Uint8)(u&255);
        return c;
    }
    if(v.t==LT_TABLE||v.t==LT_LIST){
        Table *t=AS_TAB(v);
        Value r=tab_get(t,mknum(1)), g=tab_get(t,mknum(2));
        Value b=tab_get(t,mknum(3)), a=tab_get(t,mknum(4));
        if(r.t==LT_NIL){ r=tab_get(t,cstrv("r")); g=tab_get(t,cstrv("g"));
                         b=tab_get(t,cstrv("b")); a=tab_get(t,cstrv("a")); }
        c.r=(Uint8)(r.t==LT_NUM?r.u.n:0);
        c.g=(Uint8)(g.t==LT_NUM?g.u.n:0);
        c.b=(Uint8)(b.t==LT_NUM?b.u.n:0);
        c.a=(Uint8)(a.t==LT_NUM?a.u.n:255);
        return c;
    }
    if(v.t==LT_STR){
        Str *s=AS_STR(v);
        const char *p=s->s; int len=s->len;
        if(len>0 && p[0]=='#'){ p++; len--; }
        else if(len>1 && p[0]=='0' && (p[1]=='x'||p[1]=='X')){ p+=2; len-=2; }
        else {
            for(int i=0;W_COLORS[i].name;i++)
                if(strcmp(W_COLORS[i].name,p)==0){
                    c.r=W_COLORS[i].r; c.g=W_COLORS[i].g;
                    c.b=W_COLORS[i].b; c.a=W_COLORS[i].a;
                    return c;
                }
            luc_error("window: unknown color '%s'",p);
        }
        if(len==3){
            int r=hexval((unsigned char)p[0]),g=hexval((unsigned char)p[1]),
                b=hexval((unsigned char)p[2]);
            if(r<0||g<0||b<0) luc_error("window: bad hex color");
            c.r=(Uint8)(r*17); c.g=(Uint8)(g*17); c.b=(Uint8)(b*17);
            return c;
        }
        if(len==6||len==8){
            int r=w_hex2(p),g=w_hex2(p+2),b=w_hex2(p+4);
            if(r<0||g<0||b<0) luc_error("window: bad hex color");
            c.r=(Uint8)r; c.g=(Uint8)g; c.b=(Uint8)b;
            if(len==8){ int a=w_hex2(p+6); if(a<0) luc_error("window: bad hex color");
                        c.a=(Uint8)a; }
            return c;
        }
        luc_error("window: bad color string '%s'",s->s);
    }
    luc_error("window: color must be a string, table or number (got %s)",type_name(v));
    return c;
}
static Value w_argc(LucState *L,int base,int nargs,int i){
    return i<nargs? L->stack[base+i] : NIL;
}
static void w_setcolor(SDL_Color c){
    SDL_SetRenderDrawBlendMode(W.ren,SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(W.ren,c.r,c.g,c.b,c.a);
}

/* key names */
static int w_scancodes(const char *n,SDL_Scancode *out){
    size_t len=strlen(n);
    if(len==1){
        char c=(char)tolower((unsigned char)n[0]);
        if(c>='a'&&c<='z'){ out[0]=(SDL_Scancode)(SDL_SCANCODE_A+(c-'a')); return 1; }
        if(c>='1'&&c<='9'){ out[0]=(SDL_Scancode)(SDL_SCANCODE_1+(c-'1')); return 1; }
        if(c=='0'){ out[0]=SDL_SCANCODE_0; return 1; }
        switch(c){
            case ' ': out[0]=SDL_SCANCODE_SPACE; return 1;
            case '-': out[0]=SDL_SCANCODE_MINUS; return 1;
            case '=': out[0]=SDL_SCANCODE_EQUALS; return 1;
            case '[': out[0]=SDL_SCANCODE_LEFTBRACKET; return 1;
            case ']': out[0]=SDL_SCANCODE_RIGHTBRACKET; return 1;
            case ';': out[0]=SDL_SCANCODE_SEMICOLON; return 1;
            case '\'':out[0]=SDL_SCANCODE_APOSTROPHE; return 1;
            case ',': out[0]=SDL_SCANCODE_COMMA; return 1;
            case '.': out[0]=SDL_SCANCODE_PERIOD; return 1;
            case '/': out[0]=SDL_SCANCODE_SLASH; return 1;
            case '\\':out[0]=SDL_SCANCODE_BACKSLASH; return 1;
            case '`': out[0]=SDL_SCANCODE_GRAVE; return 1;
        }
    }
    if((n[0]=='f'||n[0]=='F') && isdigit((unsigned char)n[1])){
        int k=atoi(n+1);
        if(k>=1&&k<=12){ out[0]=(SDL_Scancode)(SDL_SCANCODE_F1+k-1); return 1; }
    }
    #define KA(s,c) if(strcmp(n,s)==0){ out[0]=c; return 1; }
    KA("space",SDL_SCANCODE_SPACE) KA("enter",SDL_SCANCODE_RETURN)
    KA("return",SDL_SCANCODE_RETURN) KA("escape",SDL_SCANCODE_ESCAPE)
    KA("esc",SDL_SCANCODE_ESCAPE) KA("tab",SDL_SCANCODE_TAB)
    KA("backspace",SDL_SCANCODE_BACKSPACE) KA("delete",SDL_SCANCODE_DELETE)
    KA("insert",SDL_SCANCODE_INSERT) KA("home",SDL_SCANCODE_HOME)
    KA("end",SDL_SCANCODE_END) KA("pageup",SDL_SCANCODE_PAGEUP)
    KA("pagedown",SDL_SCANCODE_PAGEDOWN) KA("capslock",SDL_SCANCODE_CAPSLOCK)
    KA("up",SDL_SCANCODE_UP) KA("down",SDL_SCANCODE_DOWN)
    KA("left",SDL_SCANCODE_LEFT) KA("right",SDL_SCANCODE_RIGHT)
    #undef KA
    #define K2(s,a,b) if(strcmp(n,s)==0){ out[0]=a; out[1]=b; return 2; }
    K2("shift",SDL_SCANCODE_LSHIFT,SDL_SCANCODE_RSHIFT)
    K2("ctrl",SDL_SCANCODE_LCTRL,SDL_SCANCODE_RCTRL)
    K2("control",SDL_SCANCODE_LCTRL,SDL_SCANCODE_RCTRL)
    K2("alt",SDL_SCANCODE_LALT,SDL_SCANCODE_RALT)
    K2("super",SDL_SCANCODE_LGUI,SDL_SCANCODE_RGUI)
    K2("win",SDL_SCANCODE_LGUI,SDL_SCANCODE_RGUI)
    K2("cmd",SDL_SCANCODE_LGUI,SDL_SCANCODE_RGUI)
    #undef K2
    { SDL_Scancode sc=SDL_GetScancodeFromName(n);
      if(sc!=SDL_SCANCODE_UNKNOWN){ out[0]=sc; return 1; } }
    luc_error("window: unknown key name '%s'",n);
    return 0;
}

/* fonts */
#ifndef LUC_NO_TTF
static const char *W_FONTPATHS[] = {
    "DejaVuSans.ttf",       /* ships with installer */
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf",
    "/usr/share/fonts/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    "/usr/share/fonts/liberation-sans/LiberationSans-Regular.ttf",
    "/usr/share/fonts/truetype/freefont/FreeSans.ttf",
    "/usr/share/fonts/noto/NotoSans-Regular.ttf",
    "/System/Library/Fonts/Supplemental/Arial.ttf",
    "C:\\Windows\\Fonts\\segoeui.ttf",
    "C:\\Windows\\Fonts\\arial.ttf",
    "C:\\Windows\\Fonts\\consola.ttf",
    NULL
};
static void w_find_font(void){
    if(W.fontpath[0]) return;
    for(int i=0;W_FONTPATHS[i];i++){
        FILE *f=fopen(W_FONTPATHS[i],"rb");
        if(f){ fclose(f); snprintf(W.fontpath,sizeof W.fontpath,"%s",W_FONTPATHS[i]); return; }
    }
}
static TTF_Font *w_font(int size){
    if(!W.ttf_ok || !W.fontpath[0]) return NULL;
    if(size<4) size=4; if(size>256) size=256;
    for(int i=0;i<W_FONTSLOTS;i++)
        if(W.fonts[i].f && W.fonts[i].size==size){ W.fonts[i].age=++W.clock; return W.fonts[i].f; }
    TTF_Font *f=pTTF_OpenFont(W.fontpath,size);
    if(!f) return NULL;
    int slot=-1;
    for(int i=0;i<W_FONTSLOTS;i++) if(!W.fonts[i].f){ slot=i; break; }
    if(slot<0){ slot=0;
        for(int i=1;i<W_FONTSLOTS;i++) if(W.fonts[i].age<W.fonts[slot].age) slot=i;
        pTTF_CloseFont(W.fonts[slot].f); }
    W.fonts[slot].f=f; W.fonts[slot].size=size; W.fonts[slot].age=++W.clock;
    return f;
}
static void w_drop_fonts(void){
    for(int i=0;i<W_FONTSLOTS;i++){ if(W.fonts[i].f) pTTF_CloseFont(W.fonts[i].f);
                                    W.fonts[i].f=NULL; W.fonts[i].size=0; }
}
#endif

/* texture caches */
static void w_drop_sounds(void);   /* sound section below */
static void w_drop_text_cache(void){
    for(int i=0;i<W_TXTCACHE;i++){
        if(W.txt[i].tex) SDL_DestroyTexture(W.txt[i].tex);
        W.txt[i].tex=NULL; W.txt[i].txt[0]=0;
    }
}
static void w_drop_img_cache(void){
    for(int i=0;i<W_IMGCACHE;i++){
        if(W.img[i].tex) SDL_DestroyTexture(W.img[i].tex);
        W.img[i].tex=NULL; W.img[i].path[0]=0;
    }
}
/* AVIF/JPEG-XL decoders not shipped (too heavy) */
static int w_unshipped_format(const char *path){
    size_t pl=strlen(path);
    if(pl>4){
        char e4[8]; int k;
        for(k=0;k<4 && path[pl-4+k];k++){ int ch=(unsigned char)path[pl-4+k];
            e4[k]=(char)(ch>='A'&&ch<='Z'? ch+32 : ch); }
        e4[k]=0;
        char e5[8];
        if(pl>5){ for(k=0;k<5 && path[pl-5+k];k++){ int ch=(unsigned char)path[pl-5+k];
            e5[k]=(char)(ch>='A'&&ch<='Z'? ch+32 : ch); } e5[k]=0; }
        else e5[0]=0;
        if(!strcmp(e5,".avif") || !strcmp(e4,".jxl") || !strcmp(e4,".jxs")) return 1;
    }
    return 0;
}
static SDL_Texture *w_image(const char *path,int *ow,int *oh){    for(int i=0;i<W_IMGCACHE;i++)
        if(W.img[i].tex && strcmp(W.img[i].path,path)==0){
            W.img[i].age=++W.clock;
            if(ow)*ow=W.img[i].w; if(oh)*oh=W.img[i].h;
            return W.img[i].tex;
        }
    SDL_Surface *s;
#ifndef LUC_NO_IMAGE
    if(w_unshipped_format(path)) return NULL;   /* caller reports */
    if(W.has_img) s=pIMG_Load(path);
    else s=SDL_LoadBMP(path);                   /* degraded: BMP only */
#else
    s=SDL_LoadBMP(path);
#endif
    if(!s) return NULL;
    int iw=s->w, ih=s->h;
    SDL_Texture *t=SDL_CreateTextureFromSurface(W.ren,s);
    SDL_FreeSurface(s);
    if(!t) return NULL;
    SDL_SetTextureBlendMode(t,SDL_BLENDMODE_BLEND);
    int slot=-1;
    for(int i=0;i<W_IMGCACHE;i++) if(!W.img[i].tex){ slot=i; break; }
    if(slot<0){ slot=0;
        for(int i=1;i<W_IMGCACHE;i++) if(W.img[i].age<W.img[slot].age) slot=i;
        SDL_DestroyTexture(W.img[slot].tex); }
    snprintf(W.img[slot].path,sizeof W.img[slot].path,"%s",path);
    W.img[slot].tex=t; W.img[slot].w=iw; W.img[slot].h=ih; W.img[slot].age=++W.clock;
    if(ow)*ow=iw; if(oh)*oh=ih;
    return t;
}

/* text rendering */
static void w_bitmap_text(const char *s,int len,int x,int y,SDL_Color c,int size){
    int scale=size/8; if(scale<1) scale=1;
    w_setcolor(c);
    int cx=x;
    for(int i=0;i<len;i++){
        unsigned char ch=(unsigned char)s[i];
        if(ch=='\n'){ cx=x; y+=8*scale; continue; }
        if(ch<32||ch>126){ cx+=6*scale; continue; }
        const unsigned char *g=W_FONT5x7[ch-32];
        for(int col=0;col<5;col++){
            for(int row=0;row<7;row++){
                if(g[col]&(1u<<row)){
                    SDL_Rect r; r.x=cx+col*scale; r.y=y+row*scale;
                    r.w=scale; r.h=scale;
                    SDL_RenderFillRect(W.ren,&r);
                }
            }
        }
        cx+=6*scale;
    }
}
static void w_bitmap_size(const char *s,int len,int size,int *ow,int *oh){
    int scale=size/8; if(scale<1) scale=1;
    int line=0,best=0,rows=1;
    for(int i=0;i<len;i++){
        if(s[i]=='\n'){ if(line>best) best=line; line=0; rows++; }
        else line++;
    }
    if(line>best) best=line;
    *ow=best*6*scale; *oh=rows*8*scale;
}
static void w_text(const char *s,int len,int x,int y,SDL_Color c,int size){
#ifndef LUC_NO_TTF
    TTF_Font *f=w_font(size);
    if(f){
        Uint32 key=((Uint32)c.r<<24)|((Uint32)c.g<<16)|((Uint32)c.b<<8)|c.a;
        SDL_Texture *tex=NULL; int tw=0,th=0;
        int cacheable = (len<63);
        if(cacheable){
            for(int i=0;i<W_TXTCACHE;i++)
                if(W.txt[i].tex && W.txt[i].size==size && W.txt[i].col==key
                   && strcmp(W.txt[i].txt,s)==0){
                    W.txt[i].age=++W.clock;
                    tex=W.txt[i].tex; tw=W.txt[i].w; th=W.txt[i].h; break;
                }
        }
        if(!tex){
            SDL_Surface *sf=pTTF_RenderUTF8_Blended(f,s,c);
            if(!sf) return;
            tw=sf->w; th=sf->h;
            tex=SDL_CreateTextureFromSurface(W.ren,sf);
            SDL_FreeSurface(sf);
            if(!tex) return;
            SDL_SetTextureBlendMode(tex,SDL_BLENDMODE_BLEND);
            if(cacheable){
                int slot=-1;
                for(int i=0;i<W_TXTCACHE;i++) if(!W.txt[i].tex){ slot=i; break; }
                if(slot<0){ slot=0;
                    for(int i=1;i<W_TXTCACHE;i++) if(W.txt[i].age<W.txt[slot].age) slot=i;
                    SDL_DestroyTexture(W.txt[slot].tex); }
                snprintf(W.txt[slot].txt,sizeof W.txt[slot].txt,"%s",s);
                W.txt[slot].size=size; W.txt[slot].col=key;
                W.txt[slot].tex=tex; W.txt[slot].w=tw; W.txt[slot].h=th;
                W.txt[slot].age=++W.clock;
            } else {
                SDL_Rect d; d.x=x; d.y=y; d.w=tw; d.h=th;
                SDL_RenderCopy(W.ren,tex,NULL,&d);
                SDL_DestroyTexture(tex);
                return;
            }
        }
        { SDL_Rect d; d.x=x; d.y=y; d.w=tw; d.h=th;
          SDL_RenderCopy(W.ren,tex,NULL,&d); }
        return;
    }
#endif
    w_bitmap_text(s,len,x,y,c,size);
}

/* geometry */
static void w_fill_circle(int cx,int cy,int r){
    if(r<0) return;
    for(int dy=-r;dy<=r;dy++){
        int dx=(int)(sqrt((double)r*(double)r-(double)dy*(double)dy)+0.5);
        SDL_RenderDrawLine(W.ren,cx-dx,cy+dy,cx+dx,cy+dy);
    }
}
static void w_circle_outline(int cx,int cy,int r){
    int x=r,y=0,err=1-r;
    while(x>=y){
        SDL_RenderDrawPoint(W.ren,cx+x,cy+y); SDL_RenderDrawPoint(W.ren,cx+y,cy+x);
        SDL_RenderDrawPoint(W.ren,cx-y,cy+x); SDL_RenderDrawPoint(W.ren,cx-x,cy+y);
        SDL_RenderDrawPoint(W.ren,cx-x,cy-y); SDL_RenderDrawPoint(W.ren,cx-y,cy-x);
        SDL_RenderDrawPoint(W.ren,cx+y,cy-x); SDL_RenderDrawPoint(W.ren,cx+x,cy-y);
        y++;
        if(err<0) err+=2*y+1;
        else { x--; err+=2*(y-x)+1; }
    }
}
/* angle of (dx,dy) in [0,2pi); SDL y grows down, matching screen rotation */
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
static double w_ang(double dx,double dy){
    double a=atan2(dy,dx);
    return a<0? a+2*M_PI : a;
}
static int w_in_arc(double a,double a1,double a2){
    while(a1<0){ a1+=2*M_PI; a2+=2*M_PI; }
    while(a<a1) a+=2*M_PI;
    return a<=a2;
}
static void w_fill_arc(int cx,int cy,int r,double a1,double a2){
    double span=a2-a1;
    while(span<0) span+=2*M_PI;
    if(r<0) return;
    if(span>=2*M_PI){ w_fill_circle(cx,cy,r); return; }
    for(int dy=-r;dy<=r;dy++){
        int dx=(int)(sqrt((double)r*(double)r-(double)dy*(double)dy)+0.5);
        for(int x=-dx;x<=dx;x++){
            if(x==0 && dy==0){ SDL_RenderDrawPoint(W.ren,cx,cy); continue; }
            if(w_in_arc(w_ang((double)x,(double)dy),a1,a2))
                SDL_RenderDrawPoint(W.ren,cx+x,cy+dy);
        }
    }
}
static void w_arc_outline(int cx,int cy,int r,double a1,double a2){
    double span=a2-a1;
    while(span<0) span+=2*M_PI;
    int steps=r*2+16; if(steps<16) steps=16; if(steps>2048) steps=2048;
    if(span>=2*M_PI){ w_circle_outline(cx,cy,r); return; }
    for(int i=0;i<=steps;i++){
        double a=a1+span*(double)i/(double)steps;
        SDL_RenderDrawPoint(W.ren,
            cx+(int)(cos(a)*(double)r+0.5),
            cy+(int)(sin(a)*(double)r+0.5));
    }
}
static void w_fill_ellipse(int cx,int cy,int rx,int ry){
    if(rx<0||ry<0) return;
    for(int dy=-ry;dy<=ry;dy++){
        double t=1.0-(double)dy*(double)dy/((double)ry*(double)ry+1e-9);
        int dx=(int)((double)rx*sqrt(t<0?0:t)+0.5);
        SDL_RenderDrawLine(W.ren,cx-dx,cy+dy,cx+dx,cy+dy);
    }
}
static void w_ellipse_outline(int cx,int cy,int rx,int ry){
    int steps=(rx>ry?rx:ry)*2+16; if(steps<16) steps=16; if(steps>2048) steps=2048;
    for(int i=0;i<=steps;i++){
        double a=2*M_PI*(double)i/(double)steps;
        SDL_RenderDrawPoint(W.ren,
            cx+(int)(cos(a)*(double)rx+0.5),
            cy+(int)(sin(a)*(double)ry+0.5));
    }
}
static void w_fill_poly(const double *pts,int n){
    if(n<3) return;
    double miny=pts[1],maxy=pts[1];
    for(int i=1;i<n;i++){ if(pts[i*2+1]<miny) miny=pts[i*2+1];
                          if(pts[i*2+1]>maxy) maxy=pts[i*2+1]; }
    double xs[W_MAXPOLY];
    for(int y=(int)floor(miny);y<=(int)ceil(maxy);y++){
        int cnt=0;
        double yy=y+0.5;
        for(int i=0,j=n-1;i<n;j=i++){
            double y1=pts[j*2+1], y2=pts[i*2+1];
            if((y1<=yy && y2>yy)||(y2<=yy && y1>yy)){
                double t=(yy-y1)/(y2-y1);
                if(cnt<W_MAXPOLY) xs[cnt++]=pts[j*2]+t*(pts[i*2]-pts[j*2]);
            }
        }
        for(int a=1;a<cnt;a++){ double k=xs[a]; int b=a-1;
            while(b>=0&&xs[b]>k){ xs[b+1]=xs[b]; b--; } xs[b+1]=k; }
        for(int a=0;a+1<cnt;a+=2)
            SDL_RenderDrawLine(W.ren,(int)(xs[a]+0.5),y,(int)(xs[a+1]+0.5),y);
    }
}

/* lifecycle */
static void w_shutdown(void){
    if(!W.started) return;
    w_drop_text_cache();
    w_drop_img_cache();
    { int i;
      for(i=0;i<W.npads;i++) if(W.pads[i]) SDL_JoystickClose(W.pads[i]);
      W.npads=0; W.pad_seen=-2;
      if(W.pad_ready){ SDL_QuitSubSystem(SDL_INIT_JOYSTICK); W.pad_ready=0; } }
#ifndef LUC_NO_MIXER
    w_drop_sounds();
    if(W.mix_ok){ pMix_CloseAudio(); W.mix_ok=0; }
#endif
#ifndef LUC_NO_TTF
    w_drop_fonts();
#endif
    if(W.ren){ SDL_DestroyRenderer(W.ren); W.ren=NULL; }
    if(W.win){ SDL_DestroyWindow(W.win); W.win=NULL; }
    W.started=0; W.running=0;
}
static void w_atexit(void){ w_shutdown(); }

/* LUC-facing functions */

#ifndef LUC_NO_MIXER
static int w_mix_init_done=0;
static void w_audio_init(void){
    if(!W.has_mix) return;
    if(!w_mix_init_done){
        w_mix_init_done=1;
        pMix_Init(MIX_INIT_MP3|MIX_INIT_OGG|MIX_INIT_FLAC|MIX_INIT_MOD|MIX_INIT_MID);
    }
    if(!W.mix_ok && pMix_OpenAudio(44100,MIX_DEFAULT_FORMAT,2,2048)==0) W.mix_ok=1;
}
#endif
static void w_start_impl(const char *title,int ww,int hh){
    if(ww<1) ww=1; if(hh<1) hh=1;
    W.win=SDL_CreateWindow(title,SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,
                           ww,hh,SDL_WINDOW_SHOWN);
    if(!W.win) luc_error("window: cannot create window (%s)",SDL_GetError());
    W.ren=SDL_CreateRenderer(W.win,-1,SDL_RENDERER_ACCELERATED|SDL_RENDERER_PRESENTVSYNC);
    if(!W.ren) W.ren=SDL_CreateRenderer(W.win,-1,SDL_RENDERER_SOFTWARE);
    if(!W.ren){ SDL_DestroyWindow(W.win); W.win=NULL;
                luc_error("window: cannot create renderer (%s)",SDL_GetError()); }
    SDL_SetRenderDrawBlendMode(W.ren,SDL_BLENDMODE_BLEND);
    W.w=ww; W.h=hh; W.running=1; W.started=1; W.vsync=1;
    W.target_fps=0; W.delta=1.0/60.0;
    W.last_frame=SDL_GetTicks();
    W.start_time=luc_now();
    W.clock=0; W.wheel_dy=0; W.wheel_dx=0; W.textlen=0; W.textbuf[0]=0;
    memset(W.keys_prev,0,sizeof W.keys_prev);
    memset(W.keys_curr,0,sizeof W.keys_curr);
    W.mouse_state=0; W.mouse_prev=0;
    memset(W.touch,0,sizeof W.touch);
    W.touch_new=0; W.touch_lost=0;
    memset(W.pads,0,sizeof W.pads);
    W.npads=0; W.pad_ready=0; W.pad_seen=-2;
    SDL_StartTextInput();
#ifndef LUC_NO_TTF
    W.fontsize=16; w_find_font();
#endif
#ifndef LUC_NO_MIXER
    w_audio_init();
#endif
    { static int once=0; if(!once){ once=1; atexit(w_atexit); } }
}
LFN(f_w_start){ UNUSED_SELF;
    if(W.started) luc_error("window: already started");
    const char *title = nargs>=1? checkstr(L,base,nargs,0,"start")->s : "LUC";
    int ww = nargs>=2? checkint(L,base,nargs,1,"start") : 800;
    int hh = nargs>=3? checkint(L,base,nargs,2,"start") : 600;
    w_start_impl(title,ww,hh);
    RET(0,mkbool(1)); return 1;
}

LFN(f_w_close){ UNUSED_SELF; (void)base;(void)nargs;(void)L;
    w_shutdown(); return 0;
}

/* touch tracking: fingers identified by (touchId,fingerId), coords normalized */
static void w_touch_event(const SDL_TouchFingerEvent *t){
    int i, free=-1;
    for(i=0;i<W_TOUCHMAX;i++){
        if(W.touch[i].active &&
           W.touch[i].touch==(long long)t->touchId &&
           W.touch[i].finger==(long long)t->fingerId) break;
        if(!W.touch[i].active && free<0) free=i;
    }
    if(t->type==SDL_FINGERDOWN){
        if(i>=W_TOUCHMAX && free>=0){
            W.touch[free].active=1;
            W.touch[free].touch=(long long)t->touchId;
            W.touch[free].finger=(long long)t->fingerId;
            W.touch[free].x=t->x; W.touch[free].y=t->y;
            W.touch_new=1;
        } else if(i<W_TOUCHMAX){
            W.touch[i].x=t->x; W.touch[i].y=t->y;
        }
    } else if(t->type==SDL_FINGERUP){
        if(i<W_TOUCHMAX){ W.touch[i].active=0; W.touch_lost=1; }
    } else if(i<W_TOUCHMAX){
        W.touch[i].x=t->x; W.touch[i].y=t->y;
    }
}
/* gamepad hotplug: reopen only when the stick count changes */
static void w_pad_ensure(void){
    int n, k;
    if(!W.pad_ready){
        if(SDL_InitSubSystem(SDL_INIT_JOYSTICK)!=0) return;
        W.pad_ready=1;
    }
    n=SDL_NumJoysticks();
    if(n==W.pad_seen) return;
    for(k=0;k<W.npads;k++){
        if(W.pads[k]){ SDL_JoystickClose(W.pads[k]); W.pads[k]=NULL; }
    }
    W.npads=0;
    for(k=0;k<n && W.npads<W_PADMAX;k++){
        SDL_Joystick *j=SDL_JoystickOpen(k);
        if(j) W.pads[W.npads++]=j;
    }
    W.pad_seen=n;
}
static void w_pad_refresh(void){ W.pad_seen=-2; w_pad_ensure(); }
/* event pump: shared by running() and go() */
static void w_pump(void){
    SDL_Event e;
    while(SDL_PollEvent(&e)){
        switch(e.type){
            case SDL_QUIT: W.running=0; break;
            case SDL_WINDOWEVENT:
                if(e.window.event==SDL_WINDOWEVENT_CLOSE) W.running=0;
                else if(e.window.event==SDL_WINDOWEVENT_SIZE_CHANGED||
                        e.window.event==SDL_WINDOWEVENT_RESIZED){
                    W.w=e.window.data1; W.h=e.window.data2;
                }
                break;
            case SDL_MOUSEWHEEL:
                W.wheel_dy+=e.wheel.y; W.wheel_dx+=e.wheel.x; break;
            case SDL_FINGERDOWN: case SDL_FINGERUP: case SDL_FINGERMOTION:
                w_touch_event(&e.tfinger); break;
            case SDL_JOYDEVICEADDED: case SDL_JOYDEVICEREMOVED:
                w_pad_refresh(); break;
            case SDL_TEXTINPUT: {
                int n=(int)strlen(e.text.text);
                if(W.textlen+n < (int)sizeof W.textbuf-1){
                    memcpy(W.textbuf+W.textlen,e.text.text,(size_t)n);
                    W.textlen+=n; W.textbuf[W.textlen]=0;
                }
                break; }
            default: break;
        }
    }
    { const Uint8 *ks=SDL_GetKeyboardState(NULL);
      memcpy(W.keys_curr,ks,W_KEYS); }
    W.mouse_state=SDL_GetMouseState(&W.mouse_x,&W.mouse_y);
    if(W.npads>0) SDL_JoystickUpdate();
    SDL_GetWindowSize(W.win,&W.w,&W.h);
}
/* present + fps pacing + delta clock */
static void w_present(void){
    SDL_RenderPresent(W.ren);
    Uint32 now=SDL_GetTicks();
    if(W.target_fps>0){
        Uint32 want=(Uint32)(1000/W.target_fps);
        Uint32 el=now-W.last_frame;
        if(el<want){ SDL_Delay(want-el); now=SDL_GetTicks(); }
    }
    double d=(double)(now-W.last_frame)/1000.0;
    if(d<=0) d=0.0001; if(d>0.25) d=0.25;
    W.delta=d; W.last_frame=now;
}
/* per-frame input edge resets */
static void w_frame_end(void){
    memcpy(W.keys_prev,W.keys_curr,W_KEYS);
    W.mouse_prev=W.mouse_state;
    W.wheel_dy=0; W.wheel_dx=0;
    W.textlen=0; W.textbuf[0]=0;
    W.touch_new=0; W.touch_lost=0;
    W.clock++;
}
LFN(f_w_running){ UNUSED_SELF; (void)base;(void)nargs;
    if(!W.started){ RET(0,mkbool(0)); return 1; }
    w_pump();
    RET(0,mkbool(W.running)); return 1;
}

LFN(f_w_update){ UNUSED_SELF; (void)base;(void)nargs;(void)L;
    w_need();
    w_present();
    w_frame_end();
    return 0;
}

/* go(title,w,h,draw): run 60fps loop until exit. */
LFN(f_w_go){ UNUSED_SELF;
    const char *title = nargs>=1? checkstr(L,base,nargs,0,"go")->s : "LUC";
    int ww = nargs>=2? checkint(L,base,nargs,1,"go") : 800;
    int hh = nargs>=3? checkint(L,base,nargs,2,"go") : 600;
    Value fn = nargs>=4? AR(3) : NIL;
    if(fn.t!=LT_FUNC && fn.t!=LT_CFUNC)
        luc_error("window.go: argument #4 must be a function like function(dt) ... end");
    int was_started=W.started;
    if(!was_started) w_start_impl(title,ww,hh);
    if(W.target_fps==0) W.target_fps=60;
    int scratch=base+nargs+2;
    ensure_stack(L,scratch+8);
    while(W.started && W.running){
        w_pump();
        if(!W.running) break;
        L->stack[scratch]=fn;
        L->stack[scratch+1]=mknum(W.delta);
        vm_call(L,scratch,1,0);
        w_present();
        w_frame_end();
    }
    if(!was_started) w_shutdown();
    RET(0,mkbool(1)); return 1;
}

LFN(f_w_title){ UNUSED_SELF;
    w_need();
    SDL_SetWindowTitle(W.win,checkstr(L,base,nargs,0,"title")->s);
    return 0;
}
LFN(f_w_size){ UNUSED_SELF; (void)nargs;
    w_need(); RET(0,mknum(W.w)); RET(1,mknum(W.h)); return 2;
}
LFN(f_w_resize){ UNUSED_SELF;
    w_need();
    int ww=checkint(L,base,nargs,0,"resize"), hh=checkint(L,base,nargs,1,"resize");
    if(ww<1)ww=1; if(hh<1)hh=1;
    SDL_SetWindowSize(W.win,ww,hh); W.w=ww; W.h=hh;
    return 0;
}
LFN(f_w_quit){ UNUSED_SELF; (void)L;(void)base;(void)nargs;
    W.running=0; return 0;
}

/* drawing */
LFN(f_w_clear){ UNUSED_SELF;
    w_need();
    SDL_Color c = nargs>=1? w_color(w_argc(L,base,nargs,0)) : (SDL_Color){0,0,0,255};
    SDL_SetRenderDrawBlendMode(W.ren,SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(W.ren,c.r,c.g,c.b,255);
    SDL_RenderClear(W.ren);
    SDL_SetRenderDrawBlendMode(W.ren,SDL_BLENDMODE_BLEND);
    return 0;
}
LFN(f_w_pixel){ UNUSED_SELF;
    w_need();
    int x=checkint(L,base,nargs,0,"pixel"), y=checkint(L,base,nargs,1,"pixel");
    w_setcolor(w_color(w_argc(L,base,nargs,2)));
    SDL_RenderDrawPoint(W.ren,x,y); return 0;
}
LFN(f_w_line){ UNUSED_SELF;
    w_need();
    int x1=checkint(L,base,nargs,0,"line"), y1=checkint(L,base,nargs,1,"line");
    int x2=checkint(L,base,nargs,2,"line"), y2=checkint(L,base,nargs,3,"line");
    w_setcolor(w_color(w_argc(L,base,nargs,4)));
    SDL_RenderDrawLine(W.ren,x1,y1,x2,y2); return 0;
}
LFN(f_w_rect){ UNUSED_SELF;
    w_need();
    SDL_Rect r;
    r.x=checkint(L,base,nargs,0,"rect"); r.y=checkint(L,base,nargs,1,"rect");
    r.w=checkint(L,base,nargs,2,"rect"); r.h=checkint(L,base,nargs,3,"rect");
    w_setcolor(w_color(w_argc(L,base,nargs,4)));
    SDL_RenderFillRect(W.ren,&r); return 0;
}
LFN(f_w_rect_outline){ UNUSED_SELF;
    w_need();
    SDL_Rect r;
    r.x=checkint(L,base,nargs,0,"rect_outline"); r.y=checkint(L,base,nargs,1,"rect_outline");
    r.w=checkint(L,base,nargs,2,"rect_outline"); r.h=checkint(L,base,nargs,3,"rect_outline");
    w_setcolor(w_color(w_argc(L,base,nargs,4)));
    int th = nargs>=6? checkint(L,base,nargs,5,"rect_outline") : 1;
    for(int i=0;i<(th<1?1:th);i++){
        SDL_Rect q; q.x=r.x+i; q.y=r.y+i; q.w=r.w-2*i; q.h=r.h-2*i;
        if(q.w<=0||q.h<=0) break;
        SDL_RenderDrawRect(W.ren,&q);
    }
    return 0;
}
LFN(f_w_circle){ UNUSED_SELF;
    w_need();
    int x=checkint(L,base,nargs,0,"circle"), y=checkint(L,base,nargs,1,"circle");
    int r=checkint(L,base,nargs,2,"circle");
    w_setcolor(w_color(w_argc(L,base,nargs,3)));
    w_fill_circle(x,y,r); return 0;
}
LFN(f_w_circle_outline){ UNUSED_SELF;
    w_need();
    int x=checkint(L,base,nargs,0,"circle_outline"), y=checkint(L,base,nargs,1,"circle_outline");
    int r=checkint(L,base,nargs,2,"circle_outline");
    w_setcolor(w_color(w_argc(L,base,nargs,3)));
    w_circle_outline(x,y,r); return 0;
}
LFN(f_w_arc){ UNUSED_SELF;
    w_need();
    int x=checkint(L,base,nargs,0,"arc"), y=checkint(L,base,nargs,1,"arc");
    int r=checkint(L,base,nargs,2,"arc");
    double a1=checknum(L,base,nargs,3,"arc"), a2=checknum(L,base,nargs,4,"arc");
    w_setcolor(w_color(w_argc(L,base,nargs,5)));
    w_fill_arc(x,y,r,a1,a2); return 0;
}
LFN(f_w_arc_outline){ UNUSED_SELF;
    w_need();
    int x=checkint(L,base,nargs,0,"arc_outline"), y=checkint(L,base,nargs,1,"arc_outline");
    int r=checkint(L,base,nargs,2,"arc_outline");
    double a1=checknum(L,base,nargs,3,"arc_outline"), a2=checknum(L,base,nargs,4,"arc_outline");
    w_setcolor(w_color(w_argc(L,base,nargs,5)));
    w_arc_outline(x,y,r,a1,a2); return 0;
}
LFN(f_w_ellipse){ UNUSED_SELF;
    w_need();
    int x=checkint(L,base,nargs,0,"ellipse"), y=checkint(L,base,nargs,1,"ellipse");
    int rx=checkint(L,base,nargs,2,"ellipse"), ry=checkint(L,base,nargs,3,"ellipse");
    w_setcolor(w_color(w_argc(L,base,nargs,4)));
    w_fill_ellipse(x,y,rx,ry); return 0;
}
LFN(f_w_ellipse_outline){ UNUSED_SELF;
    w_need();
    int x=checkint(L,base,nargs,0,"ellipse_outline"), y=checkint(L,base,nargs,1,"ellipse_outline");
    int rx=checkint(L,base,nargs,2,"ellipse_outline"), ry=checkint(L,base,nargs,3,"ellipse_outline");
    w_setcolor(w_color(w_argc(L,base,nargs,4)));
    w_ellipse_outline(x,y,rx,ry); return 0;
}
LFN(f_w_triangle){ UNUSED_SELF;
    w_need();
    double p[6];
    for(int i=0;i<6;i++) p[i]=checknum(L,base,nargs,i,"triangle");
    w_setcolor(w_color(w_argc(L,base,nargs,6)));
    w_fill_poly(p,3); return 0;
}
LFN(f_w_polygon){ UNUSED_SELF;
    w_need();
    Table *t=checktab(L,base,nargs,0,"polygon");
    int n=t->o.type==LT_LIST? t->alen : tab_len(t);
    if(n<6 || (n&1)) luc_error("window.polygon: need a flat list [x1,y1,x2,y2,...]");
    int np=n/2; if(np>W_MAXPOLY) np=W_MAXPOLY;
    double *p=(double*)lmalloc(sizeof(double)*(size_t)np*2);
    for(int i=0;i<np*2;i++){
        Value v=tab_get(t,mknum((double)(i+1)));
        p[i]= v.t==LT_NUM? v.u.n : 0;
    }
    w_setcolor(w_color(w_argc(L,base,nargs,1)));
    int outline = nargs>=3 && truthy(w_argc(L,base,nargs,2));
    if(outline){
        for(int i=0;i<np;i++){
            int j=(i+1)%np;
            SDL_RenderDrawLine(W.ren,(int)p[i*2],(int)p[i*2+1],(int)p[j*2],(int)p[j*2+1]);
        }
    } else w_fill_poly(p,np);
    free(p);
    return 0;
}
LFN(f_w_text){ UNUSED_SELF;
    w_need();
    Str *s=checkstr(L,base,nargs,0,"text");
    int x=checkint(L,base,nargs,1,"text"), y=checkint(L,base,nargs,2,"text");
    SDL_Color c=w_color(w_argc(L,base,nargs,3));
    int size = nargs>=5? checkint(L,base,nargs,4,"text") : 16;
#ifndef LUC_NO_TTF
    if(nargs<5) size=W.fontsize;
#endif
    if(size<4) size=4;
    w_text(s->s,s->len,x,y,c,size);
    return 0;
}
static void w_measure(const char *s,int len,int size,int *ow,int *oh){
#ifndef LUC_NO_TTF
    { TTF_Font *f=w_font(size);
      if(f){ pTTF_SizeUTF8(f,s,ow,oh); return; } }
#endif
    w_bitmap_size(s,len,size,ow,oh);
}
LFN(f_w_text_size){ UNUSED_SELF;
    Str *s=checkstr(L,base,nargs,0,"text_size");
    int size = nargs>=2? checkint(L,base,nargs,1,"text_size") : 16;
#ifndef LUC_NO_TTF
    if(nargs<2) size=W.fontsize;
#endif
    { int tw,th; w_measure(s->s,s->len,size,&tw,&th);
      RET(0,mknum(tw)); RET(1,mknum(th)); }
    return 2;
}
/* centered text: text_center(s,y[,color[,size]]) */
LFN(f_w_text_center){ UNUSED_SELF;
    w_need();
    Str *s=checkstr(L,base,nargs,0,"text_center");
    int y=checkint(L,base,nargs,1,"text_center");
    SDL_Color c=w_color(w_argc(L,base,nargs,2));
    int size = nargs>=4? checkint(L,base,nargs,3,"text_center") : 16;
#ifndef LUC_NO_TTF
    if(nargs<4) size=W.fontsize;
#endif
    if(size<4) size=4;
    int tw=0,th=0; w_measure(s->s,s->len,size,&tw,&th);
    w_text(s->s,s->len,(W.w-tw)/2,y,c,size);
    return 0;
}
LFN(f_w_font){ UNUSED_SELF;
#ifdef LUC_NO_TTF
    (void)L;(void)base;(void)nargs;
    RET(0,mkbool(0)); RET(1,cstrv("built without SDL2_ttf")); return 2;
#else
    if(nargs>=1 && w_argc(L,base,nargs,0).t==LT_STR){
        Str *p=checkstr(L,base,nargs,0,"font");
        FILE *fp=fopen(p->s,"rb");
        if(!fp){ RET(0,mkbool(0)); RET(1,cstrv("cannot open font file")); return 2; }
        fclose(fp);
        w_drop_fonts(); w_drop_text_cache();
        snprintf(W.fontpath,sizeof W.fontpath,"%s",p->s);
    }
    if(nargs>=2) W.fontsize=checkint(L,base,nargs,1,"font");
    else if(nargs==1 && w_argc(L,base,nargs,0).t==LT_NUM)
        W.fontsize=checkint(L,base,nargs,0,"font");
    if(W.fontsize<4) W.fontsize=4;
    RET(0,mkbool(1)); return 1;
#endif
}
LFN(f_w_image){ UNUSED_SELF;
    w_need();
    Str *p=checkstr(L,base,nargs,0,"image");
    int x=checkint(L,base,nargs,1,"image"), y=checkint(L,base,nargs,2,"image");
    int iw=0,ih=0;
    SDL_Texture *t=w_image(p->s,&iw,&ih);
    if(!t){
        if(w_unshipped_format(p->s))
            luc_error("window.image: '%s' uses AVIF/JPEG-XL, which LUC does not ship - convert it to PNG or JPG",p->s);
#ifndef LUC_NO_IMAGE
        luc_error("window.image: cannot load '%s' (%s)",p->s,W.has_img?SDL_GetError():"SDL2_image not installed (BMP only)");
#else
        luc_error("window.image: cannot load '%s' (built without SDL2_image; "
                  "only .bmp is supported)",p->s);
#endif
    }
    SDL_Rect d; d.x=x; d.y=y;
    d.w = nargs>=4? checkint(L,base,nargs,3,"image") : iw;
    d.h = nargs>=5? checkint(L,base,nargs,4,"image") : ih;
    if(nargs>=6){
        double ang=checknum(L,base,nargs,5,"image");
        SDL_RenderCopyEx(W.ren,t,NULL,&d,ang,NULL,SDL_FLIP_NONE);
    } else SDL_RenderCopy(W.ren,t,NULL,&d);
    return 0;
}
LFN(f_w_image_size){ UNUSED_SELF;
    w_need();
    Str *p=checkstr(L,base,nargs,0,"image_size");
    int iw=0,ih=0;
    if(!w_image(p->s,&iw,&ih)){ RET(0,NIL); RET(1,cstrv("cannot load image")); return 2; }
    RET(0,mknum(iw)); RET(1,mknum(ih)); return 2;
}
/* sprites: sprite(path); draw(spr,x,y[,opts]) */
LFN(f_w_sprite){ UNUSED_SELF;
    /* no window yet; texture loads on first draw */
    Str *p=checkstr(L,base,nargs,0,"sprite");
    if(w_unshipped_format(p->s))
        luc_error("window.sprite: '%s' uses AVIF/JPEG-XL, which LUC does not ship - convert it to PNG or JPG",p->s);
    FILE *fp=fopen(p->s,"rb");
    if(!fp) luc_error("window.sprite: cannot open '%s'",p->s);
    fclose(fp);
    Table *t=tab_new(0);
    tab_set(t,cstrv("path"),mkobj(LT_STR,p));
    tab_set(t,cstrv("w"),mknum(0));
    tab_set(t,cstrv("h"),mknum(0));
    RET(0,mkobj(LT_TABLE,t)); return 1;
}
LFN(f_w_draw){ UNUSED_SELF;
    w_need();
    Table *t=checktab(L,base,nargs,0,"draw");
    int x=checkint(L,base,nargs,1,"draw"), y=checkint(L,base,nargs,2,"draw");
    Value pv=tab_get(t,cstrv("path"));
    if(pv.t!=LT_STR)
        luc_error("window.draw: argument #1 is not a sprite (make one with window.sprite(path))");
    int iw=0,ih=0;
    SDL_Texture *tex=w_image(AS_STR(pv)->s,&iw,&ih);
    if(!tex){
        if(w_unshipped_format(AS_STR(pv)->s))
            luc_error("window.draw: '%s' uses AVIF/JPEG-XL, which LUC does not ship - convert it to PNG or JPG",AS_STR(pv)->s);
#ifndef LUC_NO_IMAGE
        luc_error("window.draw: cannot load '%s' (%s)",AS_STR(pv)->s,W.has_img?SDL_GetError():"SDL2_image not installed (BMP only)");
#else
        luc_error("window.draw: cannot load '%s' (built without SDL2_image; only .bmp is supported)",AS_STR(pv)->s);
#endif
    }
    /* fill size on first draw (preloaded w/o window) */
    tab_set(t,cstrv("w"),mknum((double)iw));
    tab_set(t,cstrv("h"),mknum((double)ih));
    double scale=1.0, angle=0.0; int alpha=255, flipm=0, centered=0;
    if(nargs>=4 && AR(3).t==LT_TABLE){
        Table *o=AS_TAB(AR(3)); Value v;
        v=tab_get(o,cstrv("scale"));  if(v.t==LT_NUM) scale=v.u.n;
        v=tab_get(o,cstrv("rotate")); if(v.t==LT_NUM) angle=v.u.n;
        v=tab_get(o,cstrv("alpha"));
        if(v.t==LT_NUM){ alpha=(int)v.u.n; if(alpha<0)alpha=0; if(alpha>255)alpha=255; }
        v=tab_get(o,cstrv("flip"));
        if(v.t==LT_STR){
            if(!strcmp(AS_STR(v)->s,"x")) flipm|=SDL_FLIP_HORIZONTAL;
            else if(!strcmp(AS_STR(v)->s,"y")) flipm|=SDL_FLIP_VERTICAL;
            else if(!strcmp(AS_STR(v)->s,"xy")) flipm|=SDL_FLIP_HORIZONTAL|SDL_FLIP_VERTICAL;
        }
        v=tab_get(o,cstrv("center")); if(truthy(v)) centered=1;
    }
    SDL_Rect d;
    d.w=(int)(iw*scale); d.h=(int)(ih*scale);
    if(d.w<1)d.w=1; if(d.h<1)d.h=1;
    d.x=centered? x-d.w/2 : x;
    d.y=centered? y-d.h/2 : y;
    if(alpha<255) SDL_SetTextureAlphaMod(tex,(Uint8)alpha);
    if(angle!=0.0 || flipm || centered){
        SDL_Point c; c.x=d.w/2; c.y=d.h/2;
        SDL_RenderCopyEx(W.ren,tex,NULL,&d,angle,&c,(SDL_RendererFlip)flipm);
    } else SDL_RenderCopy(W.ren,tex,NULL,&d);
    if(alpha<255) SDL_SetTextureAlphaMod(tex,255);
    return 0;
}
LFN(f_w_clip){ UNUSED_SELF;
    w_need();
    if(nargs==0){ SDL_RenderSetClipRect(W.ren,NULL); return 0; }
    SDL_Rect r;
    r.x=checkint(L,base,nargs,0,"clip"); r.y=checkint(L,base,nargs,1,"clip");
    r.w=checkint(L,base,nargs,2,"clip"); r.h=checkint(L,base,nargs,3,"clip");
    SDL_RenderSetClipRect(W.ren,&r); return 0;
}

/* input */
static int w_keystate(LucState *L,int base,int nargs,int mode){
    const char *n=checkstr(L,base,nargs,0,"key")->s;
    SDL_Scancode sc[2]; int k=w_scancodes(n,sc);
    for(int i=0;i<k;i++){
        int cur=W.keys_curr[sc[i]], prv=W.keys_prev[sc[i]];
        if(mode==0 && cur) return 1;
        if(mode==1 && cur && !prv) return 1;
        if(mode==2 && !cur && prv) return 1;
    }
    return 0;
}
LFN(f_w_key){ UNUSED_SELF; RET(0,mkbool(w_keystate(L,base,nargs,0))); return 1; }
LFN(f_w_key_pressed){ UNUSED_SELF; RET(0,mkbool(w_keystate(L,base,nargs,1))); return 1; }
LFN(f_w_key_released){ UNUSED_SELF; RET(0,mkbool(w_keystate(L,base,nargs,2))); return 1; }

LFN(f_w_mouse){ UNUSED_SELF; (void)nargs;
    RET(0,mknum(W.mouse_x)); RET(1,mknum(W.mouse_y));
    RET(2,mkbool(W.mouse_state&SDL_BUTTON(SDL_BUTTON_LEFT)));
    RET(3,mkbool(W.mouse_state&SDL_BUTTON(SDL_BUTTON_RIGHT)));
    RET(4,mkbool(W.mouse_state&SDL_BUTTON(SDL_BUTTON_MIDDLE)));
    return 5;
}
static Uint32 w_mbutton(LucState *L,int base,int nargs){
    if(nargs<1) return SDL_BUTTON(SDL_BUTTON_LEFT);
    const char *b=checkstr(L,base,nargs,0,"mouse")->s;
    if(strcmp(b,"right")==0)  return SDL_BUTTON(SDL_BUTTON_RIGHT);
    if(strcmp(b,"middle")==0) return SDL_BUTTON(SDL_BUTTON_MIDDLE);
    return SDL_BUTTON(SDL_BUTTON_LEFT);
}
LFN(f_w_mouse_pressed){ UNUSED_SELF;
    Uint32 m=w_mbutton(L,base,nargs);
    RET(0,mkbool((W.mouse_state&m)&&!(W.mouse_prev&m))); return 1;
}
LFN(f_w_mouse_released){ UNUSED_SELF;
    Uint32 m=w_mbutton(L,base,nargs);
    RET(0,mkbool(!(W.mouse_state&m)&&(W.mouse_prev&m))); return 1;
}
LFN(f_w_mouse_wheel){ UNUSED_SELF; (void)nargs;
    RET(0,mknum(W.wheel_dy)); RET(1,mknum(W.wheel_dx)); return 2;
}
LFN(f_w_text_input){ UNUSED_SELF; (void)nargs;
    RET(0,strv(W.textbuf,W.textlen)); return 1;
}
LFN(f_w_cursor){ UNUSED_SELF;
    int show = nargs<1 || truthy(w_argc(L,base,nargs,0));
    SDL_ShowCursor(show?SDL_ENABLE:SDL_DISABLE); return 0;
}
LFN(f_w_mouse_grab){ UNUSED_SELF;
    w_need();
    int on = nargs<1 || truthy(w_argc(L,base,nargs,0));
    SDL_SetWindowGrab(W.win,on?SDL_TRUE:SDL_FALSE); return 0;
}
LFN(f_w_mouse_set){ UNUSED_SELF;
    w_need();
    int x=checkint(L,base,nargs,0,"mouse_set"), y=checkint(L,base,nargs,1,"mouse_set");
    SDL_WarpMouseInWindow(W.win,x,y); return 0;
}

/* touch: active fingers as a list of {x, y, id} */
LFN(f_w_touches){ UNUSED_SELF; (void)base;(void)nargs;
    w_need();
    Table *t=tab_new(1);
    for(int i=0;i<W_TOUCHMAX;i++){
        if(!W.touch[i].active) continue;
        Table *f=tab_new(0);
        tab_set(f,cstrv("x"),mknum(W.touch[i].x*(double)W.w));
        tab_set(f,cstrv("y"),mknum(W.touch[i].y*(double)W.h));
        tab_set(f,cstrv("id"),mknum((double)W.touch[i].finger));
        list_push(t,mkobj(LT_TABLE,f));
    }
    RET(0,mkobj(LT_LIST,t)); return 1;
}
LFN(f_w_touch_pressed){ UNUSED_SELF; (void)L;(void)base;(void)nargs;
    w_need(); RET(0,mkbool(W.touch_new)); return 1;
}
LFN(f_w_touch_released){ UNUSED_SELF; (void)L;(void)base;(void)nargs;
    w_need(); RET(0,mkbool(W.touch_lost)); return 1;
}

/* gamepad: sticks opened lazily, refreshed on hotplug */
LFN(f_w_pad_count){ UNUSED_SELF; (void)L;(void)base;(void)nargs;
    w_need(); w_pad_ensure(); RET(0,mknum(W.npads)); return 1;
}
static SDL_Joystick *w_pad_at(LucState *L,int base,int nargs,int i,const char *fn){
    w_need(); w_pad_ensure();
    int p=checkint(L,base,nargs,i,fn);
    if(p<0||p>=W.npads) luc_error("window.%s: pad #%d out of range (have %d)",fn,p,W.npads);
    return W.pads[p];
}
LFN(f_w_pad_button){ UNUSED_SELF;
    SDL_Joystick *j=w_pad_at(L,base,nargs,0,"pad_button");
    int b=checkint(L,base,nargs,1,"pad_button");
    if(b<0||b>=SDL_JoystickNumButtons(j)){ RET(0,mkbool(0)); return 1; }
    RET(0,mkbool(SDL_JoystickGetButton(j,b))); return 1;
}
LFN(f_w_pad_axis){ UNUSED_SELF;
    SDL_Joystick *j=w_pad_at(L,base,nargs,0,"pad_axis");
    int a=checkint(L,base,nargs,1,"pad_axis");
    if(a<0||a>=SDL_JoystickNumAxes(j)){ RET(0,mknum(0)); return 1; }
    RET(0,mknum((double)SDL_JoystickGetAxis(j,a)/32767.0)); return 1;
}
LFN(f_w_pad_name){ UNUSED_SELF;
    SDL_Joystick *j=w_pad_at(L,base,nargs,0,"pad_name");
    const char *n=SDL_JoystickName(j);
    RET(0,cstrv(n?n:"pad")); return 1;
}

/* timing */
LFN(f_w_fps){ UNUSED_SELF;
    if(nargs==0){ RET(0,mknum(W.delta>0?1.0/W.delta:0)); return 1; }
    int n=checkint(L,base,nargs,0,"fps");
    W.target_fps = n>0? n : 0;
    return 0;
}
LFN(f_w_delta){ UNUSED_SELF; (void)base;(void)nargs;
    RET(0,mknum(W.delta)); return 1;
}
LFN(f_w_time){ UNUSED_SELF; (void)base;(void)nargs;
    RET(0,mknum(W.started? luc_now()-W.start_time : 0)); return 1;
}

/* advanced */
LFN(f_w_fullscreen){ UNUSED_SELF;
    w_need();
    int on = nargs<1 || truthy(w_argc(L,base,nargs,0));
    if(SDL_SetWindowFullscreen(W.win,on?SDL_WINDOW_FULLSCREEN_DESKTOP:0)!=0){
        RET(0,mkbool(0)); RET(1,cstrv(SDL_GetError())); return 2;
    }
    W.fullscreen=on;
    SDL_GetWindowSize(W.win,&W.w,&W.h);
    RET(0,mkbool(1)); return 1;
}
LFN(f_w_vsync){ UNUSED_SELF;
    w_need();
    int on = nargs<1 || truthy(w_argc(L,base,nargs,0));
#if SDL_VERSION_ATLEAST(2,0,18)
    if(SDL_RenderSetVSync(W.ren,on)!=0){
        RET(0,mkbool(0)); RET(1,cstrv(SDL_GetError())); return 2;
    }
    W.vsync=on; RET(0,mkbool(1)); return 1;
#else
    (void)on;
    RET(0,mkbool(0));
    RET(1,cstrv("vsync toggling needs SDL 2.0.18+"));
    return 2;
#endif
}
LFN(f_w_icon){ UNUSED_SELF;
    w_need();
    Str *p=checkstr(L,base,nargs,0,"icon");
    SDL_Surface *s;
#ifndef LUC_NO_IMAGE
    if(W.has_img) s=pIMG_Load(p->s);
    else s=SDL_LoadBMP(p->s);
#else
    s=SDL_LoadBMP(p->s);
#endif
    if(!s){ RET(0,mkbool(0)); RET(1,cstrv("cannot load icon")); return 2; }
    SDL_SetWindowIcon(W.win,s);
    SDL_FreeSurface(s);
    RET(0,mkbool(1)); return 1;
}
LFN(f_w_screenshot){ UNUSED_SELF;
    w_need();
    Str *p=checkstr(L,base,nargs,0,"screenshot");
    SDL_Surface *s=SDL_CreateRGBSurfaceWithFormat(0,W.w,W.h,32,SDL_PIXELFORMAT_ARGB8888);
    if(!s){ RET(0,mkbool(0)); RET(1,cstrv(SDL_GetError())); return 2; }
    if(SDL_RenderReadPixels(W.ren,NULL,SDL_PIXELFORMAT_ARGB8888,s->pixels,s->pitch)!=0){
        SDL_FreeSurface(s);
        RET(0,mkbool(0)); RET(1,cstrv(SDL_GetError())); return 2;
    }
    int rc;
#ifndef LUC_NO_IMAGE
    if(p->len>4 && strcmp(p->s+p->len-4,".bmp")==0) rc=SDL_SaveBMP(s,p->s);
    else if(W.has_img) rc=pIMG_SavePNG(s,p->s);
    else { SDL_FreeSurface(s); luc_error("window.screenshot: PNG needs SDL2_image (not installed) - use a .bmp path"); }
#else
    rc=SDL_SaveBMP(s,p->s);
#endif
    SDL_FreeSurface(s);
    if(rc!=0){ RET(0,mkbool(0)); RET(1,cstrv(SDL_GetError())); return 2; }
    RET(0,mkbool(1)); return 1;
}

/* window placement + displays */
LFN(f_w_minimize){ UNUSED_SELF; (void)L;(void)base;(void)nargs;
    w_need(); SDL_MinimizeWindow(W.win); return 0;
}
LFN(f_w_maximize){ UNUSED_SELF; (void)L;(void)base;(void)nargs;
    w_need(); SDL_MaximizeWindow(W.win); return 0;
}
LFN(f_w_restore){ UNUSED_SELF; (void)L;(void)base;(void)nargs;
    w_need(); SDL_RestoreWindow(W.win); return 0;
}
LFN(f_w_window_pos){ UNUSED_SELF; (void)nargs;
    w_need();
    int x=0,y=0; SDL_GetWindowPosition(W.win,&x,&y);
    RET(0,mknum(x)); RET(1,mknum(y)); return 2;
}
LFN(f_w_move_window){ UNUSED_SELF;
    w_need();
    int x=checkint(L,base,nargs,0,"move_window"), y=checkint(L,base,nargs,1,"move_window");
    SDL_SetWindowPosition(W.win,x,y); return 0;
}
LFN(f_w_display_count){ UNUSED_SELF; (void)L;(void)base;(void)nargs;
    int n=SDL_GetNumVideoDisplays(); RET(0,mknum(n<0?0:n)); return 1;
}
LFN(f_w_display_size){ UNUSED_SELF;
    int i = nargs>=1? checkint(L,base,nargs,0,"display_size") : 0;
    SDL_Rect r;
    if(SDL_GetDisplayBounds(i,&r)!=0){ RET(0,mkbool(0)); RET(1,cstrv(SDL_GetError())); return 2; }
    RET(0,mknum(r.w)); RET(1,mknum(r.h)); return 2;
}

/* system helpers (love.system equivalents) */
LFN(f_w_clipboard){ UNUSED_SELF;
    if(nargs>=1 && w_argc(L,base,nargs,0).t!=LT_NIL){
        Str *s=checkstr(L,base,nargs,0,"clipboard");
        if(SDL_SetClipboardText(s->s)!=0){ RET(0,mkbool(0)); RET(1,cstrv(SDL_GetError())); return 2; }
        RET(0,mkbool(1)); return 1;
    }
    if(!SDL_HasClipboardText()){ RET(0,NIL); return 1; }
    { char *t=SDL_GetClipboardText();
      if(!t){ RET(0,NIL); return 1; }
      RET(0,strv(t,(int)strlen(t))); SDL_free(t); return 1; }
}
LFN(f_w_message){ UNUSED_SELF;
    w_need();
    Str *title=checkstr(L,base,nargs,0,"message");
    Str *text = nargs>=2? checkstr(L,base,nargs,1,"message") : title;
    if(SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION,title->s,text->s,W.win)!=0){
        RET(0,mkbool(0)); RET(1,cstrv(SDL_GetError())); return 2;
    }
    RET(0,mkbool(1)); return 1;
}
LFN(f_w_open_url){ UNUSED_SELF;
    Str *u=checkstr(L,base,nargs,0,"open_url");
#if SDL_VERSION_ATLEAST(2,0,14)
    if(SDL_OpenURL(u->s)!=0){ RET(0,mkbool(0)); RET(1,cstrv(SDL_GetError())); return 2; }
    RET(0,mkbool(1)); return 1;
#elif defined(_WIN32)
    if((int)(intptr_t)ShellExecuteA(NULL,"open",u->s,NULL,NULL,SW_SHOWNORMAL)>32){
        RET(0,mkbool(1)); return 1;
    }
    RET(0,mkbool(0)); return 1;
#else
    (void)u;
    RET(0,mkbool(0)); RET(1,cstrv("open_url needs SDL 2.0.14+")); return 2;
#endif
}
LFN(f_w_os_name){ UNUSED_SELF; (void)L;(void)base;(void)nargs;
    RET(0,cstrv(SDL_GetPlatform())); return 1;
}

/* sound (SDL_mixer): WAV built-in, rest need DLLs */
#ifndef LUC_NO_MIXER
static void w_drop_sounds(void){
    for(int i=0;i<W_SNDCACHE;i++){
        if(W.snd[i].chunk){ pMix_FreeChunk(W.snd[i].chunk); W.snd[i].chunk=NULL; }
        W.snd[i].path[0]=0;
    }
    if(W.music){ pMix_FreeMusic(W.music); W.music=NULL; }
    W.musicpath[0]=0;
}
static Mix_Chunk *w_sound(const char *path){
    for(int i=0;i<W_SNDCACHE;i++)
        if(W.snd[i].chunk && strcmp(W.snd[i].path,path)==0){
            W.snd[i].age=++W.clock;
            return W.snd[i].chunk;
        }
    Mix_Chunk *c=pMix_LoadWAV(path);
    if(!c) return NULL;
    (void)c;
    int slot=-1;
    for(int i=0;i<W_SNDCACHE;i++) if(!W.snd[i].chunk){ slot=i; break; }
    if(slot<0){ slot=0;
        for(int i=1;i<W_SNDCACHE;i++) if(W.snd[i].age<W.snd[slot].age) slot=i;
        pMix_FreeChunk(W.snd[slot].chunk); }
    snprintf(W.snd[slot].path,sizeof W.snd[slot].path,"%s",path);
    W.snd[slot].chunk=c; W.snd[slot].age=++W.clock;
    return c;
}
static void w_need_mix(const char *fn){
    if(!W.mix_ok){
#ifndef LUC_NO_MIXER
        w_audio_init();   /* reopen after window close */
#endif
    }
    if(!W.mix_ok)
        luc_error("window.%s: no audio device (sound support unavailable)",fn);
}
static int w_opt_volume(Table *o){
    Value v=tab_get(o,cstrv("volume"));
    if(v.t==LT_NUM){ int p=(int)v.u.n; if(p<0)p=0; if(p>100)p=100; return p*128/100; }
    return -1;
}
/* loop: true/-1=forever, N=N plays, else once */
static int w_opt_loops(Table *o){
    Value v=tab_get(o,cstrv("loop"));
    if(v.t==LT_BOOL) return v.u.b? -1 : 0;
    if(v.t==LT_NUM){
        if(v.u.n<0) return -1;
        int n=(int)v.u.n;
        return n>=1? n-1 : 0;
    }
    return 0;
}
static Table *w_sound_handle(const char *path){
    Table *t=tab_new(0);
    tab_set(t,cstrv("kind"),cstrv("sound"));
    tab_set(t,cstrv("path"),cstrv(path));
    return t;
}
static Mix_Chunk *w_sound_arg(LucState *L,int base,int nargs,int i,const char *fn){
    Value a=AR(i);
    const char *path=NULL;
    if(a.t==LT_STR) path=AS_STR(a)->s;
    else if(a.t==LT_TABLE || a.t==LT_LIST){
        Value pv=tab_get(AS_TAB(a),cstrv("path"));
        if(pv.t==LT_STR) path=AS_STR(pv)->s;
    }
    if(!path) luc_error("window.%s: expected a sound (window.sound(path) or \"path\")",fn);
    Mix_Chunk *c=w_sound(path);
    if(!c) luc_error("window.%s: cannot load '%s' (%s)",fn,path,SDL_GetError());
    return c;
}
LFN(f_w_sound){ UNUSED_SELF;
    w_need_mix("sound");
    Str *p=checkstr(L,base,nargs,0,"sound");
    if(!w_sound(p->s)) luc_error("window.sound: cannot load '%s' (%s)",p->s,SDL_GetError());
    RET(0,mkobj(LT_TABLE,w_sound_handle(p->s))); return 1;
}
/* play(snd[,opts]) -> bool */
LFN(f_w_play){ UNUSED_SELF;
    w_need_mix("play");
    Mix_Chunk *c=w_sound_arg(L,base,nargs,0,"play");
    int loops=0, vol=-1;
    if(nargs>=2 && AR(1).t==LT_TABLE){
        Table *o=AS_TAB(AR(1));
        loops=w_opt_loops(o); vol=w_opt_volume(o);
    }
    int ch=pMix_PlayChannel(-1,c,loops);
    if(ch<0){ RET(0,mkbool(0)); return 1; }
    if(vol>=0) pMix_Volume(ch,vol);
    RET(0,mkbool(1)); return 1;
}
LFN(f_w_stop){ UNUSED_SELF;
    (void)L;(void)base;(void)nargs;
#ifndef LUC_NO_MIXER
    if(W.mix_ok) pMix_HaltChannel(-1);
#endif
    return 0;
}
LFN(f_w_pause_sound){ UNUSED_SELF;
    (void)L;(void)base;(void)nargs;
#ifndef LUC_NO_MIXER
    if(W.mix_ok) pMix_Pause(-1);
#endif
    return 0;
}
LFN(f_w_resume_sound){ UNUSED_SELF;
    (void)L;(void)base;(void)nargs;
#ifndef LUC_NO_MIXER
    if(W.mix_ok) pMix_Resume(-1);
#endif
    return 0;
}
static Table *w_music_handle(const char *path){
    Table *t=tab_new(0);
    tab_set(t,cstrv("kind"),cstrv("music"));
    tab_set(t,cstrv("path"),cstrv(path));
    return t;
}
static const char *w_music_path(LucState *L,int base,int nargs,int i,const char *fn){
    Value a=AR(i);
    if(a.t==LT_STR) return AS_STR(a)->s;
    if(a.t==LT_TABLE || a.t==LT_LIST){
        Value pv=tab_get(AS_TAB(a),cstrv("path"));
        if(pv.t==LT_STR) return AS_STR(pv)->s;
    }
    luc_error("window.%s: expected music (window.music(path) or \"path\")",fn);
    return NULL;
}
LFN(f_w_music){ UNUSED_SELF;
    w_need_mix("music");
    Str *p=checkstr(L,base,nargs,0,"music");
    /* fail fast on typos */
    Mix_Music *m=pMix_LoadMUS(p->s);
    if(!m) luc_error("window.music: cannot load '%s' (%s)",p->s,SDL_GetError());
    pMix_FreeMusic(m);
    RET(0,mkobj(LT_TABLE,w_music_handle(p->s))); return 1;
}
/* play_music(m[,opts]); loop=-1 forever */
LFN(f_w_play_music){ UNUSED_SELF;
    w_need_mix("play_music");
    const char *path=w_music_path(L,base,nargs,0,"play_music");
    int loops=-1, vol=-1;
    if(nargs>=2 && AR(1).t==LT_TABLE){
        Table *o=AS_TAB(AR(1));
        Value lv=tab_get(o,cstrv("loop"));
        if(lv.t==LT_BOOL) loops=lv.u.b? -1 : 0;
        else if(lv.t==LT_NUM) loops=(int)lv.u.n;
        vol=w_opt_volume(o);
    }
    if(!W.music || strcmp(W.musicpath,path)!=0){
        if(W.music){ pMix_FreeMusic(W.music); W.music=NULL; }
        W.music=pMix_LoadMUS(path);
        if(!W.music) luc_error("window.play_music: cannot load '%s' (%s)",path,SDL_GetError());
        snprintf(W.musicpath,sizeof W.musicpath,"%s",path);
    }
    if(pMix_PlayMusic(W.music,loops)!=0)
        luc_error("window.play_music: cannot play '%s' (%s)",path,SDL_GetError());
    if(vol>=0) pMix_VolumeMusic(vol);
    RET(0,mkbool(1)); return 1;
}
LFN(f_w_stop_music){ UNUSED_SELF;
    (void)L;(void)base;(void)nargs;
#ifndef LUC_NO_MIXER
    if(W.mix_ok) pMix_HaltMusic();
#endif
    return 0;
}
LFN(f_w_pause_music){ UNUSED_SELF;
    (void)L;(void)base;(void)nargs;
#ifndef LUC_NO_MIXER
    if(W.mix_ok) pMix_PauseMusic();
#endif
    return 0;
}
LFN(f_w_resume_music){ UNUSED_SELF;
    (void)L;(void)base;(void)nargs;
#ifndef LUC_NO_MIXER
    if(W.mix_ok) pMix_ResumeMusic();
#endif
    return 0;
}
LFN(f_w_music_volume){ UNUSED_SELF;
    int v=nargs>=1? checkint(L,base,nargs,0,"music_volume") : 100;
    if(v<0)v=0; if(v>100)v=100;
#ifndef LUC_NO_MIXER
    if(W.mix_ok) pMix_VolumeMusic(v*128/100);
#endif
    return 0;
}
LFN(f_w_sound_volume){ UNUSED_SELF;
    int v=nargs>=1? checkint(L,base,nargs,0,"sound_volume") : 100;
    if(v<0)v=0; if(v>100)v=100;
#ifndef LUC_NO_MIXER
    if(W.mix_ok) pMix_Volume(-1,v*128/100);
#endif
    return 0;
}
#endif /* LUC_NO_MIXER */

/* load DLLs at runtime; missing degrade gracefully */
static void w_load_satellites(void){
    static int done=0; if(done) return; done=1;
#ifndef LUC_NO_TTF
    w_hTTF=W_LIB_OPEN(
#ifdef _WIN32
        "SDL2_ttf.dll"
#else
        "libSDL2_ttf-2.0.so.0"
#endif
    );
    if(w_hTTF){
        pTTF_Init=(w_TTF_Init_t)W_LIB_SYM(w_hTTF,"TTF_Init");
        pTTF_OpenFont=(w_TTF_OpenFont_t)W_LIB_SYM(w_hTTF,"TTF_OpenFont");
        pTTF_CloseFont=(w_TTF_CloseFont_t)W_LIB_SYM(w_hTTF,"TTF_CloseFont");
        pTTF_RenderUTF8_Blended=(w_TTF_RenderUTF8_Blended_t)W_LIB_SYM(w_hTTF,"TTF_RenderUTF8_Blended");
        pTTF_SizeUTF8=(w_TTF_SizeUTF8_t)W_LIB_SYM(w_hTTF,"TTF_SizeUTF8");
        if(pTTF_Init&&pTTF_OpenFont&&pTTF_CloseFont&&pTTF_RenderUTF8_Blended&&pTTF_SizeUTF8)
            W.has_ttf=1;
    }
#endif
#ifndef LUC_NO_IMAGE
    w_hIMG=W_LIB_OPEN(
#ifdef _WIN32
        "SDL2_image.dll"
#else
        "libSDL2_image-2.0.so.0"
#endif
    );
    if(w_hIMG){
        pIMG_Init=(w_IMG_Init_t)W_LIB_SYM(w_hIMG,"IMG_Init");
        pIMG_Load=(w_IMG_Load_t)W_LIB_SYM(w_hIMG,"IMG_Load");

        pIMG_SavePNG=(w_IMG_SavePNG_t)W_LIB_SYM(w_hIMG,"IMG_SavePNG");
        if(pIMG_Init&&pIMG_Load&&pIMG_SavePNG)
            W.has_img=1;
    }
#endif
#ifndef LUC_NO_MIXER
    w_hMIX=W_LIB_OPEN(
#ifdef _WIN32
        "SDL2_mixer.dll"
#else
        "libSDL2_mixer-2.0.so.0"
#endif
    );
    if(w_hMIX){
        pMix_Init=(w_Mix_Init_t)W_LIB_SYM(w_hMIX,"Mix_Init");
        pMix_OpenAudio=(w_Mix_OpenAudio_t)W_LIB_SYM(w_hMIX,"Mix_OpenAudio");
        pMix_CloseAudio=(w_Mix_CloseAudio_t)W_LIB_SYM(w_hMIX,"Mix_CloseAudio");
        pMix_LoadWAV=(w_Mix_LoadWAV_t)W_LIB_SYM(w_hMIX,"Mix_LoadWAV");
        pMix_FreeChunk=(w_Mix_FreeChunk_t)W_LIB_SYM(w_hMIX,"Mix_FreeChunk");
        pMix_PlayChannel=(w_Mix_PlayChannel_t)W_LIB_SYM(w_hMIX,"Mix_PlayChannel");
        pMix_Volume=(w_Mix_Volume_t)W_LIB_SYM(w_hMIX,"Mix_Volume");
        pMix_HaltChannel=(w_Mix_HaltChannel_t)W_LIB_SYM(w_hMIX,"Mix_HaltChannel");
        pMix_Pause=(w_Mix_Pause_t)W_LIB_SYM(w_hMIX,"Mix_Pause");
        pMix_Resume=(w_Mix_Resume_t)W_LIB_SYM(w_hMIX,"Mix_Resume");
        pMix_LoadMUS=(w_Mix_LoadMUS_t)W_LIB_SYM(w_hMIX,"Mix_LoadMUS");
        pMix_FreeMusic=(w_Mix_FreeMusic_t)W_LIB_SYM(w_hMIX,"Mix_FreeMusic");
        pMix_PlayMusic=(w_Mix_PlayMusic_t)W_LIB_SYM(w_hMIX,"Mix_PlayMusic");
        pMix_HaltMusic=(w_Mix_HaltMusic_t)W_LIB_SYM(w_hMIX,"Mix_HaltMusic");
        pMix_PauseMusic=(w_Mix_PauseMusic_t)W_LIB_SYM(w_hMIX,"Mix_PauseMusic");
        pMix_ResumeMusic=(w_Mix_ResumeMusic_t)W_LIB_SYM(w_hMIX,"Mix_ResumeMusic");
        pMix_VolumeMusic=(w_Mix_VolumeMusic_t)W_LIB_SYM(w_hMIX,"Mix_VolumeMusic");

        if(pMix_Init&&pMix_OpenAudio&&pMix_CloseAudio&&pMix_LoadWAV&&pMix_FreeChunk&&
           pMix_PlayChannel&&pMix_Volume&&pMix_HaltChannel&&pMix_Pause&&pMix_Resume&&
           pMix_LoadMUS&&pMix_FreeMusic&&
           pMix_PlayMusic&&pMix_HaltMusic&&pMix_PauseMusic&&pMix_ResumeMusic&&
           pMix_VolumeMusic)
            W.has_mix=1;
    }
#endif
}
/* module table */
Value lucL_window_module(void){
    static int sdl_ready=0;
    if(!sdl_ready){
        SDL_SetMainReady();
        if(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_TIMER)!=0)
            luc_error("window: SDL2 could not initialise (%s)",SDL_GetError());
        w_load_satellites();
#ifndef LUC_NO_TTF
        if(W.has_ttf && pTTF_Init()==0) W.ttf_ok=1;
#endif
#ifndef LUC_NO_IMAGE
        if(W.has_img) pIMG_Init(IMG_INIT_PNG|IMG_INIT_JPG);
#endif
#ifndef LUC_NO_MIXER
        w_audio_init();
#endif
        sdl_ready=1;
    }
    Table *t=tab_new(0);
    reg(t,"start",f_w_start);         reg(t,"close",f_w_close);
    reg(t,"running",f_w_running);     reg(t,"update",f_w_update);
    reg(t,"go",f_w_go);
    reg(t,"title",f_w_title);         reg(t,"size",f_w_size);
    reg(t,"resize",f_w_resize);       reg(t,"quit",f_w_quit);

    reg(t,"clear",f_w_clear);         reg(t,"pixel",f_w_pixel);
    reg(t,"line",f_w_line);           reg(t,"rect",f_w_rect);
    reg(t,"rect_outline",f_w_rect_outline);
    reg(t,"circle",f_w_circle);       reg(t,"circle_outline",f_w_circle_outline);
    reg(t,"arc",f_w_arc);             reg(t,"arc_outline",f_w_arc_outline);
    reg(t,"ellipse",f_w_ellipse);     reg(t,"ellipse_outline",f_w_ellipse_outline);
    reg(t,"triangle",f_w_triangle);   reg(t,"polygon",f_w_polygon);
    reg(t,"text",f_w_text);           reg(t,"text_size",f_w_text_size);
    reg(t,"text_center",f_w_text_center);
    reg(t,"font",f_w_font);           reg(t,"image",f_w_image);
    reg(t,"image_size",f_w_image_size); reg(t,"clip",f_w_clip);
    reg(t,"sprite",f_w_sprite);       reg(t,"draw",f_w_draw);

    reg(t,"key",f_w_key);             reg(t,"key_pressed",f_w_key_pressed);
    reg(t,"key_released",f_w_key_released);
    reg(t,"mouse",f_w_mouse);         reg(t,"mouse_pressed",f_w_mouse_pressed);
    reg(t,"mouse_released",f_w_mouse_released);
    reg(t,"mouse_wheel",f_w_mouse_wheel);
    reg(t,"mouse_grab",f_w_mouse_grab); reg(t,"mouse_set",f_w_mouse_set);
    reg(t,"text_input",f_w_text_input); reg(t,"cursor",f_w_cursor);
    reg(t,"touches",f_w_touches);
    reg(t,"touch_pressed",f_w_touch_pressed);
    reg(t,"touch_released",f_w_touch_released);
    reg(t,"pad_count",f_w_pad_count); reg(t,"pad_button",f_w_pad_button);
    reg(t,"pad_axis",f_w_pad_axis);   reg(t,"pad_name",f_w_pad_name);

    reg(t,"fps",f_w_fps);             reg(t,"delta",f_w_delta);
    reg(t,"time",f_w_time);

    reg(t,"fullscreen",f_w_fullscreen); reg(t,"vsync",f_w_vsync);
    reg(t,"icon",f_w_icon);           reg(t,"screenshot",f_w_screenshot);
    reg(t,"minimize",f_w_minimize);   reg(t,"maximize",f_w_maximize);
    reg(t,"restore",f_w_restore);
    reg(t,"window_pos",f_w_window_pos); reg(t,"move_window",f_w_move_window);
    reg(t,"display_count",f_w_display_count);
    reg(t,"display_size",f_w_display_size);
    reg(t,"clipboard",f_w_clipboard); reg(t,"message",f_w_message);
    reg(t,"open_url",f_w_open_url);   reg(t,"os_name",f_w_os_name);

#ifndef LUC_NO_MIXER
    reg(t,"sound",f_w_sound);         reg(t,"play",f_w_play);
    reg(t,"stop",f_w_stop);
    reg(t,"pause_sound",f_w_pause_sound);
    reg(t,"resume_sound",f_w_resume_sound);
    reg(t,"music",f_w_music);         reg(t,"play_music",f_w_play_music);
    reg(t,"stop_music",f_w_stop_music);
    reg(t,"pause_music",f_w_pause_music);
    reg(t,"resume_music",f_w_resume_music);
    reg(t,"music_volume",f_w_music_volume);
    reg(t,"sound_volume",f_w_sound_volume);
#endif

    tab_set(t,cstrv("_VERSION"),cstrv("luc.window 0.2 (SDL2)"));
#ifndef LUC_NO_TTF
    tab_set(t,cstrv("has_ttf"),mkbool(W.ttf_ok));
#else
    tab_set(t,cstrv("has_ttf"),mkbool(0));
#endif
#ifndef LUC_NO_IMAGE
    tab_set(t,cstrv("has_image"),mkbool(W.has_img));
#else
    tab_set(t,cstrv("has_image"),mkbool(0));
#endif
#ifndef LUC_NO_MIXER
    tab_set(t,cstrv("has_sound"),mkbool(W.mix_ok));
#else
    tab_set(t,cstrv("has_sound"),mkbool(0));
#endif
    return mkobj(LT_TABLE,t);
}
#else  /* !LUC_WINDOW: stub that reports the build-time error */

Value lucL_window_module(void){
    luc_error("module 'window' is not available: this build of LUC has no "
              "SDL2 support.\nRebuild with: make luc-window");
    return NIL;
}
#endif /* LUC_WINDOW */


/* luc_lib_net.c */
/* net lib: non-blocking TCP+HTTP with LUC retry. */
#if defined(_WIN32)
#  include <winsock2.h>
#  include <ws2tcpip.h>
   typedef SOCKET sock_t;
#  define SOCK_INVALID INVALID_SOCKET
#  define sock_closefd closesocket
#  define sock_wouldblock() (WSAGetLastError()==WSAEWOULDBLOCK)
#  define sock_eintr() (WSAGetLastError()==WSAEINTR)
#  define sock_errcode() ((int)WSAGetLastError())
#else
#  include <sys/types.h>
#  include <sys/socket.h>
#  include <netdb.h>
#  include <unistd.h>
#  include <fcntl.h>
#  include <errno.h>
#  include <string.h>
#  include <sys/select.h>
#  include <sys/time.h>
   typedef int sock_t;
#  define SOCK_INVALID (-1)
#  define sock_closefd close
#  define sock_wouldblock() (errno==EWOULDBLOCK||errno==EAGAIN)
#  define sock_eintr() (errno==EINTR)
#  define sock_errcode() (errno)
#endif

static int net_started=0;
static void net_startup(void){
    if(net_started) return;
#if defined(_WIN32)
    WSADATA wd;
    if(WSAStartup(MAKEWORD(2,2),&wd)!=0) luc_error("net: WSAStartup failed");
#endif
    srand((unsigned)time(NULL)^(unsigned)luc_now());
    net_started=1;
}
static Socket *checksock(LucState *L,int base,int nargs,int i,const char *fn){
    Value v=AR(i);
    if(v.t!=LT_SOCKET) luc_error("bad argument #%d to '%s' (socket expected, got %s)",i+1,fn,type_name(v));
    Socket *s=AS_SOCK(v);
    if(s->closed) luc_error("'%s' on a closed socket",fn);
    return s;
}
static int ws_build_frame(const char *p,size_t n,char **out,size_t *outlen);
static int ws_fill(Socket *s,sock_t fd,void *tls);
static int ws_pull_message(Socket *s,sock_t fd,void *tls,char **outp,size_t *outn,
                           size_t maxmsg,char *err,size_t errcap);
static void sock_set_nonblock(sock_t fd){
#if defined(_WIN32)
    u_long m=1; ioctlsocket(fd,FIONBIO,&m);
#else
    int f=fcntl(fd,F_GETFL,0); if(f>=0) fcntl(fd,F_SETFL,f|O_NONBLOCK);
#endif
}
/* one-shot helpers: single select(), no scheduler (fast ops). */
static int sock_wait_writable(sock_t fd,double timeout){
    fd_set w; FD_ZERO(&w);
#if defined(_WIN32)
    FD_SET(fd,&w);
#else
    if(fd<0||fd>=FD_SETSIZE) return 0;
    FD_SET(fd,&w);
#endif
    struct timeval tv;
    tv.tv_sec=(long)timeout; tv.tv_usec=(long)((timeout-(long)timeout)*1000000);
    return select((int)(fd+1),NULL,&w,NULL,&tv)>0;
}
static void sock_set_timeout(sock_t fd,int isrecv,double sec){
    if(sec<0) return;
#if defined(_WIN32)
    DWORD ms=(DWORD)(sec*1000);
    setsockopt(fd,SOL_SOCKET,isrecv?SO_RCVTIMEO:SO_SNDTIMEO,(const char*)&ms,sizeof ms);
#else
    struct timeval tv;
    tv.tv_sec=(long)sec; tv.tv_usec=(long)((sec-(long)sec)*1000000);
    setsockopt(fd,SOL_SOCKET,isrecv?SO_RCVTIMEO:SO_SNDTIMEO,&tv,sizeof tv);
#endif
}
static void sock_set_blocking(sock_t fd,int blocking){
#if defined(_WIN32)
    u_long m=blocking?0:1; ioctlsocket(fd,FIONBIO,&m);
#else
    int f=fcntl(fd,F_GETFL,0);
    if(f>=0) fcntl(fd,F_SETFL,blocking?(f&~O_NONBLOCK):(f|O_NONBLOCK));
#endif
}
static void net_errmsg(char *buf,size_t sz,const char *what){
    snprintf(buf,sz,"%s (network error %d)",what,sock_errcode());
}
/* TLS via Schannel (Windows only), blocking+validated. */
#if defined(_WIN32)
#  ifndef SECURITY_WIN32
#  define SECURITY_WIN32
#  endif
#  include <sspi.h>
#  include <schannel.h>
typedef struct {
    CredHandle cred; CtxtHandle ctx;
    SecPkgContext_StreamSizes sizes;
    int cred_ok, ctx_ok;
    char *enc;   size_t enclen, enccap;   /* leftover encrypted bytes */
    char *pend;  size_t pendlen, pendcap; /* decrypted unread bytes */
} TLSSession;
static void tls_free_session(TLSSession *s){
    if(!s) return;
    if(s->ctx_ok) DeleteSecurityContext(&s->ctx);
    if(s->cred_ok) FreeCredentialsHandle(&s->cred);
    free(s->enc); free(s->pend); free(s);
}
static int tls_send_all(sock_t fd,const char *p,size_t n){
    while(n>0){
        int r=send(fd,p,(int)(n>16384?16384:n),0);
        if(r<=0) return 0;
        p+=r; n-=(size_t)r;
    }
    return 1;
}
/* blocking handshake; 0 ok, -1 error. */
static int tls_connect_fd(sock_t fd,const char *hostname,TLSSession **out,
                          char *err,size_t errcap){
    TLSSession *s=(TLSSession*)calloc(1,sizeof(TLSSession));
    if(!s){ snprintf(err,errcap,"out of memory"); return -1; }
    *out=NULL;
    TimeStamp expiry;
    SECURITY_STATUS st=AcquireCredentialsHandleA(NULL,UNISP_NAME,
        SECPKG_CRED_OUTBOUND,NULL,NULL,NULL,NULL,&s->cred,&expiry);
    if(st!=SEC_E_OK){ snprintf(err,errcap,"tls: no credentials (%ld)",(long)st); free(s); return -1; }
    s->cred_ok=1;
    DWORD flags=ISC_REQ_SEQUENCE_DETECT|ISC_REQ_REPLAY_DETECT|
                ISC_REQ_CONFIDENTIALITY|ISC_REQ_ALLOCATE_MEMORY|ISC_REQ_STREAM;
    SecBufferDesc inb, outb;
    SecBuffer inbuf[2], outbuf[1];
    int first=1, done=0, need_read=0, guard=0;
    /* Bytes received from the server but not consumed yet. A TLS record (the certificate
       chain, mostly) often arrives in several TCP segments: on SEC_E_INCOMPLETE_MESSAGE we
       must keep what we have and read more, never start over with a fresh buffer. */
    char *hb=NULL; size_t hlen=0, hcap=0;
    while(!done){
        if(++guard>400){
            snprintf(err,errcap,"tls: handshake did not finish");
            free(hb); tls_free_session(s); return -1;
        }
        if(!first && (need_read || hlen==0)){
            if(hcap-hlen<16384){
                size_t nc=hcap?hcap*2:32768;
                while(nc-hlen<16384) nc*=2;
                char *np=(char*)realloc(hb,nc);
                if(!np){ snprintf(err,errcap,"out of memory"); free(hb); tls_free_session(s); return -1; }
                hb=np; hcap=nc;
            }
            int n=recv(fd,hb+hlen,(int)(hcap-hlen),0);
            if(n<=0){
                snprintf(err,errcap,"tls: handshake cut off");
                free(hb); tls_free_session(s); return -1;
            }
            hlen+=(size_t)n;
            need_read=0;
        }
        outbuf[0].pvBuffer=NULL; outbuf[0].cbBuffer=0;
        outbuf[0].BufferType=SECBUFFER_TOKEN;
        outb.ulVersion=SECBUFFER_VERSION; outb.cBuffers=1; outb.pBuffers=outbuf;
        inb.ulVersion=SECBUFFER_VERSION;
        if(first){
            inb.cBuffers=0; inb.pBuffers=NULL;
        } else {
            inbuf[0].pvBuffer=hb; inbuf[0].cbBuffer=(unsigned long)hlen;
            inbuf[0].BufferType=SECBUFFER_TOKEN;
            inbuf[1].pvBuffer=NULL; inbuf[1].cbBuffer=0;
            inbuf[1].BufferType=SECBUFFER_EMPTY;
            inb.cBuffers=2; inb.pBuffers=inbuf;
        }
        DWORD outf=0;
        /* MinGW needs phNewContext=&s->ctx or later calls fail SEC_E_QOP. */
        st=InitializeSecurityContextA(&s->cred,first?NULL:&s->ctx,
            (SEC_CHAR*)hostname,flags,0,0,first?NULL:&inb,0,&s->ctx,&outb,&outf,NULL);
        s->ctx_ok=1;
        if(outbuf[0].cbBuffer>0 && outbuf[0].pvBuffer){
            if(!tls_send_all(fd,(const char*)outbuf[0].pvBuffer,outbuf[0].cbBuffer)){
                snprintf(err,errcap,"tls: handshake send failed");
                FreeContextBuffer(outbuf[0].pvBuffer);
                free(hb); tls_free_session(s); return -1;
            }
            FreeContextBuffer(outbuf[0].pvBuffer);
        }
        if(st==SEC_E_INCOMPLETE_MESSAGE){ need_read=1; continue; }   /* keep hb, read more */
        if(!first){
            /* input consumed, except a SECBUFFER_EXTRA tail that belongs to the next step */
            size_t extra=0;
            if(inbuf[1].BufferType==SECBUFFER_EXTRA) extra=inbuf[1].cbBuffer;
            if(extra>hlen) extra=hlen;
            if(extra>0 && extra<hlen) memmove(hb,hb+hlen-extra,extra);
            hlen=extra;
        }
        first=0;
        if(st==SEC_E_OK){ done=1; break; }
        if(st==SEC_I_CONTINUE_NEEDED){
            if(hlen==0) need_read=1;
            continue;
        }
        if(st==SEC_I_INCOMPLETE_CREDENTIALS){
            snprintf(err,errcap,"tls: server asks for a client certificate");
            free(hb); tls_free_session(s); return -1;
        }
        snprintf(err,errcap,"tls: handshake failed (0x%08lX)",(unsigned long)st);
        free(hb); tls_free_session(s); return -1;
    }
    /* anything after the server's Finished is already application data: hand it to tls_recv */
    if(hlen>0){
        s->enc=(char*)malloc(hlen>32768?hlen:32768);
        if(!s->enc){ snprintf(err,errcap,"out of memory"); free(hb); tls_free_session(s); return -1; }
        s->enccap=hlen>32768?hlen:32768;
        memcpy(s->enc,hb,hlen);
        s->enclen=hlen;
    }
    free(hb);
    if(QueryContextAttributesA(&s->ctx,SECPKG_ATTR_STREAM_SIZES,&s->sizes)!=SEC_E_OK){
        snprintf(err,errcap,"tls: cannot query stream sizes");
        tls_free_session(s); return -1;
    }
    *out=s;
    return 0;
}
static int tls_send(TLSSession *s,sock_t fd,const char *p,size_t n){
    size_t chunk=s->sizes.cbMaximumMessage;
    if(chunk<1024) chunk=1024;
    size_t total=s->sizes.cbHeader+chunk+s->sizes.cbTrailer;
    char *b=(char*)malloc(total);
    if(!b) return -1;
    while(n>0){
        size_t k=n>chunk?chunk:n;
        SecBuffer bufs[4];
        SecBufferDesc d;
        bufs[0].BufferType=SECBUFFER_STREAM_HEADER;
        bufs[0].pvBuffer=b; bufs[0].cbBuffer=s->sizes.cbHeader;
        bufs[1].BufferType=SECBUFFER_DATA;
        bufs[1].pvBuffer=b+s->sizes.cbHeader; bufs[1].cbBuffer=(unsigned long)k;
        memcpy(bufs[1].pvBuffer,p,k);
        bufs[2].BufferType=SECBUFFER_STREAM_TRAILER;
        bufs[2].pvBuffer=b+s->sizes.cbHeader+k; bufs[2].cbBuffer=s->sizes.cbTrailer;
        bufs[3].BufferType=SECBUFFER_EMPTY; bufs[3].pvBuffer=NULL; bufs[3].cbBuffer=0;
        d.ulVersion=SECBUFFER_VERSION; d.cBuffers=4; d.pBuffers=bufs;
        if(EncryptMessage(&s->ctx,0,&d,0)!=SEC_E_OK){ free(b); return -1; }
        size_t w=bufs[0].cbBuffer+bufs[1].cbBuffer+bufs[2].cbBuffer;
        if(!tls_send_all(fd,b,w)){ free(b); return -1; }
        p+=k; n-=k;
    }
    free(b);
    return 0;
}
/* >0 bytes, 0 close, -1 error */
static int tls_recv(TLSSession *s,sock_t fd,char *out,size_t max){
    if(s->pendlen>0){
        size_t k=s->pendlen>max?max:s->pendlen;
        memcpy(out,s->pend,k);
        memmove(s->pend,s->pend+k,s->pendlen-k);
        s->pendlen-=k;
        return (int)k;
    }
    char rbuf[16384];
    int have_enc=(s->enclen>0);   /* bytes left over from the handshake: decrypt before reading */
    for(;;){
        if(!have_enc){
            size_t off=s->enclen;
            if(off+sizeof rbuf>s->enccap){
                size_t nc=s->enccap?s->enccap*2:32768;
                while(nc<off+sizeof rbuf) nc*=2;
                char *np=(char*)realloc(s->enc,nc);
                if(!np) return -1;
                s->enc=np; s->enccap=nc;
            }
            int n=recv(fd,rbuf,sizeof rbuf,0);
            if(n==0) return 0;
            if(n<0) return sock_wouldblock()?-2:-1;
            memcpy(s->enc+off,rbuf,(size_t)n);
            s->enclen=off+(size_t)n;
        }
        have_enc=0;
        for(;;){
            SecBuffer bufs[4];
            bufs[0].pvBuffer=s->enc; bufs[0].cbBuffer=(unsigned long)s->enclen;
            bufs[0].BufferType=SECBUFFER_DATA;
            bufs[1].BufferType=SECBUFFER_EMPTY; bufs[1].pvBuffer=NULL; bufs[1].cbBuffer=0;
            bufs[2].BufferType=SECBUFFER_EMPTY; bufs[2].pvBuffer=NULL; bufs[2].cbBuffer=0;
            bufs[3].BufferType=SECBUFFER_EMPTY; bufs[3].pvBuffer=NULL; bufs[3].cbBuffer=0;
            SecBufferDesc d;
            d.ulVersion=SECBUFFER_VERSION; d.cBuffers=4; d.pBuffers=bufs;
            SECURITY_STATUS st=DecryptMessage(&s->ctx,&d,0,NULL);
            if(st==SEC_E_INCOMPLETE_MESSAGE) break;   /* need more */
            if(st!=SEC_E_OK&&st!=SEC_I_RENEGOTIATE) return -1;
            {
                char *data=NULL; size_t dlen=0, extralen=0;
                char *extra=NULL;
                for(int i=0;i<4;i++){
                    if(bufs[i].BufferType==SECBUFFER_DATA&&bufs[i].cbBuffer>0){
                        data=(char*)bufs[i].pvBuffer; dlen=bufs[i].cbBuffer;
                    }
                    if(bufs[i].BufferType==SECBUFFER_EXTRA&&bufs[i].cbBuffer>0){
                        extra=(char*)bufs[i].pvBuffer; extralen=bufs[i].cbBuffer;
                    }
                }
                /* data/extra alias enc: copy data first (else clobbers). */
                if(dlen>0){
                    size_t k=dlen>max?max:dlen;
                    memcpy(out,data,k);
                    if(dlen>k){   /* stash rest */
                        if(s->pendlen+dlen-k>s->pendcap){
                            size_t nc=s->pendcap?s->pendcap*2:8192;
                            while(nc<s->pendlen+dlen-k) nc*=2;
                            char *np=(char*)realloc(s->pend,nc);
                            if(!np) return -1;
                            s->pend=np; s->pendcap=nc;
                        }
                        memcpy(s->pend+s->pendlen,data+k,dlen-k);
                        s->pendlen+=dlen-k;
                    }
                    if(extra) memmove(s->enc,extra,extralen);
                    s->enclen=extralen;
                    return (int)k;
                }
                if(extra) memmove(s->enc,extra,extralen);
                s->enclen=extralen;
                if(st==SEC_I_RENEGOTIATE) continue;
                return 0;
            }
        }
    }
}
#else
typedef struct { int unused; } TLSSession;
static void tls_free_session(TLSSession *s){ (void)s; }
static int tls_connect_fd(sock_t fd,const char *hostname,TLSSession **out,
                          char *err,size_t errcap){
    (void)fd; (void)hostname; (void)out;
    snprintf(err,errcap,"tls: https needs a Windows build in this version");
    return -1;
}
static int tls_send(TLSSession *s,sock_t fd,const char *p,size_t n){
    (void)s; (void)fd; (void)p; (void)n; return -1;
}
static int tls_recv(TLSSession *s,sock_t fd,char *out,size_t max){
    (void)s; (void)fd; (void)out; (void)max; return -1;
}
#endif
static Socket *sock_wrap(sock_t fd,int isserver){
    return sock_new((intptr_t)fd,isserver);
}
void net_socket_close_fd(Socket *s){
    if(!s||s->closed) return;
    s->closed=1;
    if(s->isws && (sock_t)s->fd!=SOCK_INVALID){
        /* best-effort masked close handshake. */
        unsigned char cf[6]={0x88,0x80,0x12,0x34,0x56,0x78};
        send((sock_t)s->fd,(const char*)cf,6,0);
    }
    if((sock_t)s->fd!=SOCK_INVALID) sock_closefd((sock_t)s->fd);
    s->fd=(intptr_t)SOCK_INVALID;
    tls_free_session((TLSSession*)s->tlsctx); s->tlsctx=NULL;
    free(s->rbuf); s->rbuf=NULL; s->rlen=s->rcap=0;
    free(s->frag); s->frag=NULL; s->fraglen=s->fragcap=0;
}
/* scheduler-pumped connect with timeout. */
static sock_t net_connect_to(const char *host,int port,double timeout,char *err,size_t errcap){
    char ports[16]; snprintf(ports,sizeof ports,"%d",port);
    struct addrinfo hints, *list=NULL, *ai;
    memset(&hints,0,sizeof hints);
    hints.ai_family=AF_UNSPEC; hints.ai_socktype=SOCK_STREAM;
    if(getaddrinfo(host,ports,&hints,&list)!=0 || !list){
        snprintf(err,errcap,"cannot resolve '%s'",host);
        return SOCK_INVALID;
    }
    sock_t out=SOCK_INVALID;
    for(ai=list;ai;ai=ai->ai_next){
        sock_t fd=socket(ai->ai_family,ai->ai_socktype,ai->ai_protocol);
        if(fd==SOCK_INVALID) continue;
        sock_set_nonblock(fd);
        if(connect(fd,ai->ai_addr,(int)ai->ai_addrlen)==0){ out=fd; break; }
#if defined(_WIN32)
        if(WSAGetLastError()!=WSAEWOULDBLOCK){ sock_closefd(fd); continue; }
#else
        if(errno!=EINPROGRESS){ sock_closefd(fd); continue; }
#endif
        /* fast one-shot wait */
        int ok=0;
        if(sock_wait_writable(fd,timeout<0?5:timeout)){
            int e=0; socklen_t el=sizeof e;
            getsockopt(fd,SOL_SOCKET,SO_ERROR,(char*)&e,&el);
            if(e==0) ok=1;
        }
        if(ok){ out=fd; break; }
        sock_closefd(fd);
    }
    freeaddrinfo(list);
    if(out==SOCK_INVALID) snprintf(err,errcap,"cannot connect to %s:%d",host,port);
    return out;
}
LFN(f_net_connect){
    Str *host=checkstr(L,base,nargs,0,"connect");
    int port=nargs>=2?checkint(L,base,nargs,1,"connect"):80;
    double timeout=nargs>=3?checknum(L,base,nargs,2,"connect"):5;
    char *h=(char*)malloc((size_t)host->len+1);
    if(!h) luc_error("net: out of memory");
    memcpy(h,host->s,(size_t)host->len); h[host->len]=0;
    char err[160]; err[0]=0;
    sock_t fd=net_connect_to(h,port,timeout,err,sizeof err);
    free(h);
    if(fd==SOCK_INVALID){ RET(0,NIL); RET(1,cstrv(err)); return 2; }
    RET(0,mkobj(LT_SOCKET,sock_wrap(fd,0))); return 1;
}
LFN(f_net_serve){
    int port=nargs>=1?checkint(L,base,nargs,0,"serve"):8000;
    int backlog=nargs>=2?checkint(L,base,nargs,1,"serve"):16;
    if(backlog<1) backlog=1; if(backlog>128) backlog=128;
    sock_t fd=socket(AF_INET,SOCK_STREAM,0);
    if(fd==SOCK_INVALID){ char e[96]; net_errmsg(e,sizeof e,"serve: socket"); RET(0,NIL); RET(1,cstrv(e)); return 2; }
    {
        int one=1;
        setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,(const char*)&one,sizeof one);
    }
    struct sockaddr_in a; memset(&a,0,sizeof a);
    a.sin_family=AF_INET; a.sin_port=htons((unsigned short)port);
    a.sin_addr.s_addr=htonl(INADDR_ANY);
    if(bind(fd,(struct sockaddr*)&a,sizeof a)!=0||listen(fd,backlog)!=0){
        char e[96]; net_errmsg(e,sizeof e,"serve: bind/listen");
        sock_closefd(fd); RET(0,NIL); RET(1,cstrv(e)); return 2;
    }
    sock_set_nonblock(fd);
    RET(0,mkobj(LT_SOCKET,sock_wrap(fd,1))); return 1;
}
/* one non-blocking accept; nil if empty. */
LFN(f_sock_accept_try){
    Socket *s=checksock(L,base,nargs,0,"accept");
    if(!s->isserver) luc_error("'accept' on a client socket (serve() first)");
    sock_t c=accept((sock_t)s->fd,NULL,NULL);
    if(c!=SOCK_INVALID){
        sock_set_nonblock(c);
        RET(0,mkobj(LT_SOCKET,sock_wrap(c,0))); return 1;
    }
    if(!sock_wouldblock()){ char e[96]; net_errmsg(e,sizeof e,"accept"); RET(0,NIL); RET(1,cstrv(e)); return 2; }
    RET(0,NIL); return 1;
}
LFN(f_sock_send){
    Socket *s=checksock(L,base,nargs,0,"send");
    Str *d=nargs>=2?checkstr(L,base,nargs,1,"send"):NULL;
    if(!d||d->len<=0){ RET(0,mknum(0)); return 1; }
    const char *p=d->s; size_t total=(size_t)d->len;
    char *frame=NULL; size_t framelen=0;
    if(s->isws){
        /* blocking write is atomic (single-threaded). */
        if(ws_build_frame(d->s,(size_t)d->len,&frame,&framelen)!=0){
            RET(0,NIL); RET(1,cstrv("message too large")); return 2;
        }
        p=frame; total=framelen;
        sock_set_blocking((sock_t)s->fd,1);
    }
    int sent=0;
    double t0=luc_now();
    while((size_t)sent<total){
        if(s->tlsctx){
            /* all-or-nothing here */
            if(tls_send((TLSSession*)s->tlsctx,(sock_t)s->fd,p+sent,total-(size_t)sent)!=0){
                char e[96];
                snprintf(e,sizeof e,"send: %s",luc_now()-t0>20?"timeout":"failed");
                free(frame);
                if(s->isws) sock_set_blocking((sock_t)s->fd,0);
                RET(0,NIL); RET(1,cstrv(e)); return 2;
            }
            sent=(int)total; break;
        }
#if defined(_WIN32)
        int n=send((sock_t)s->fd,p+sent,(int)(total-(size_t)sent),0);
#else
        ssize_t n=send((sock_t)s->fd,p+sent,total-(size_t)sent,0);
#endif
        if(n>0){ sent+=n; continue; }
        if(n==0||!sock_wouldblock()){ char e[96]; net_errmsg(e,sizeof e,"send"); free(frame);
            if(s->isws) sock_set_blocking((sock_t)s->fd,0);
            RET(0,NIL); RET(1,cstrv(e)); return 2; }
        if(luc_now()-t0>30){ free(frame);
            if(s->isws) sock_set_blocking((sock_t)s->fd,0);
            RET(0,NIL); RET(1,cstrv("send: timeout")); return 2; }
        luc_sleep(0.005);
    }
    free(frame);
    if(s->isws) sock_set_blocking((sock_t)s->fd,0);
    RET(0,mknum((double)(d->len))); return 1;
}
/* one non-blocking recv; LUC closure retries with task.wait. */
LFN(f_sock_recv_try){
    if(getenv("LUC_RAWLOG")){
        fprintf(stderr,"RAW nargs=%d t0=%d t1=%d\n",nargs,
            nargs>0?AR(0).t:-9,nargs>1?AR(1).t:-9);
    }
    Socket *s=checksock(L,base,nargs,0,"recv");
    int max=8192;
    if(nargs>=2 && AR(1).t!=LT_NIL) max=checkint(L,base,nargs,1,"recv");
    if(max<1) max=1; if(max>65536) max=65536;
    if(s->isws){
        int fr=ws_fill(s,(sock_t)s->fd,s->tlsctx);
        if(fr<0){ RET(0,NIL); RET(1,cstrv("closed")); return 2; }
        char *msg=NULL; size_t mlen=0; char err[128]; err[0]=0;
        int pr=ws_pull_message(s,(sock_t)s->fd,(TLSSession*)s->tlsctx,
                               &msg,&mlen,(size_t)max,err,sizeof err);
        if(pr>0){ Value v=strv(msg,mlen); free(msg); RET(0,v); return 1; }
        if(pr<0){ free(msg); RET(0,NIL); RET(1,cstrv(err[0]?err:"closed")); return 2; }
        RET(0,NIL); return 1;
    }
    char *buf=(char*)malloc((size_t)max+1);
    if(!buf) luc_error("net: out of memory");
#if defined(_WIN32)
    int n=recv((sock_t)s->fd,buf,max,0);
#else
    ssize_t n=recv((sock_t)s->fd,buf,(size_t)max,0);
#endif
    if(n>0){ Value v=strv(buf,(int)n); free(buf); RET(0,v); return 1; }
    if(n==0){ free(buf); RET(0,NIL); RET(1,cstrv("closed")); return 2; }
    if(!sock_wouldblock()){ char e[96]; net_errmsg(e,sizeof e,"recv"); free(buf); RET(0,NIL); RET(1,cstrv(e)); return 2; }
    free(buf);
    RET(0,NIL); return 1;
}
LFN(f_sock_close){
    Value v=AR(0);
    if(v.t!=LT_SOCKET) luc_error("bad argument #1 to 'close' (socket expected, got %s)",type_name(v));
    net_socket_close_fd(AS_SOCK(v));
    RET(0,mkbool(1)); return 1;
}
/* minimal HTTP/1.0 (no TLS) */
static int http_has_chunked(const char *h,size_t n){
    /* chunked transfer check */
    for(size_t i=0;i+17<n;i++){
        size_t k=0;
        const char *needle="transfer-encoding";
        while(k<17 && i+k<n &&
              (h[i+k]==needle[k]||h[i+k]==needle[k]-32)) k++;
        if(k==17){
            size_t j=i+17;
            while(j<n && h[j]!='\r' && h[j]!='\n') j++;
            for(size_t t=i;t<j;t++){
                const char *c="chunked"; size_t q=0;
                while(q<7 && t+q<j && (h[t+q]==c[q]||h[t+q]==c[q]-32)) q++;
                if(q==7) return 1;
            }
            return 0;
        }
    }
    return 0;
}
static int http_status(const char *h,size_t n){
    /* "HTTP/1.x CODE ..." */
    size_t i=0;
    while(i<n && h[i]!=' ') i++;
    int code=0;
    while(i<n && h[i]==' ') i++;
    while(i<n && h[i]>='0' && h[i]<='9'){ code=code*10+(h[i]-'0'); i++; }
    return code;
}
/* chunked decode in place */
static size_t http_dechunk(char *p,size_t n){
    size_t r=0, w=0;
    while(r<n){
        while(r<n && (p[r]=='\r' || p[r]=='\n')) r++;
        unsigned sz=0;
        while(r<n && p[r]!='\r' && p[r]!='\n'){
            char c=p[r];
            sz*=16;
            if(c>='0'&&c<='9') sz+=(unsigned)(c-'0');
            else if(c>='a'&&c<='f') sz+=(unsigned)(c-'a'+10);
            else if(c>='A'&&c<='F') sz+=(unsigned)(c-'A'+10);
            else break;
            r++;
        }
        while(r<n && p[r]!='\n') r++;
        if(r<n) r++;
        if(sz==0) break;
        if(r+sz>n) sz=n-r;
        memmove(p+w,p+r,sz); r+=sz; w+=sz;
    }
    return w;
}
/* plain/TLS transport for net_http */
static int hsend(TLSSession *tls,sock_t fd,const char *p,size_t n,
                 char *err,size_t errcap){
    size_t off=0;
    while(off<n){
        int r;
        if(tls) r=(tls_send(tls,fd,p+off,n-off)==0)?(int)(n-off):-1;
#if defined(_WIN32)
        else r=send(fd,p+off,(int)(n-off),0);
#else
        else r=(int)send(fd,p+off,n-off,0);
#endif
        if(r>0){ off+=(size_t)r; continue; }
        snprintf(err,errcap,"http: send failed"); return 0;
    }
    return 1;
}
static int net_http(const char *url,const char *method,const char *body,int bodylen,
                    const char *ctype,const char *xhdrs,
                    char **out_body,size_t *out_len,int *out_code,
                    char *err,size_t errcap){
    const char *p=url;
    int ishttps=0;
    if(strncmp(p,"http://",7)==0) p+=7;
    else if(strncmp(p,"https://",8)==0){ p+=8; ishttps=1; }
    else { snprintf(err,errcap,"bad url (need http(s)://host/path)"); return 0; }
    const char *slash=strchr(p,'/');
    const char *hostend=slash?slash:p+strlen(p);
    char host[256]; int port=ishttps?443:80;
    const char *colon=strchr(p,':');
    if(colon && colon<hostend){
        size_t hl=(size_t)(colon-p);
        if(hl>=sizeof host) hl=sizeof host-1;
        memcpy(host,p,hl); host[hl]=0;
        port=atoi(colon+1); if(port<=0||port>65535) port=ishttps?443:80;
    } else {
        size_t hl=(size_t)(hostend-p);
        if(hl>=sizeof host) hl=sizeof host-1;
        memcpy(host,p,hl); host[hl]=0;
    }
    const char *path=slash?slash:"/";
    char req[4096];
    int rn;
    if(body && bodylen>0)
        rn=snprintf(req,sizeof req,"%s %s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\nContent-Type: %s\r\nContent-Length: %d\r\n%s\r\n\r\n",
                    method,path,host,ctype?ctype:"application/json",bodylen,
                    xhdrs?xhdrs:"");
    else
        rn=snprintf(req,sizeof req,"%s %s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n%s\r\n\r\n",
                    method,path,host,xhdrs?xhdrs:"");
    if(rn<=0||rn>=(int)sizeof req-1){ snprintf(err,errcap,"url too long"); return 0; }
    sock_t fd=net_connect_to(host,port,10,err,errcap);
    if(fd==SOCK_INVALID) return 0;
    /* one-shot HTTP: blocking with timeouts */
    sock_set_blocking(fd,1);
    sock_set_timeout(fd,1,30); sock_set_timeout(fd,0,30);
    TLSSession *tls=NULL;
    if(ishttps){
        if(tls_connect_fd(fd,host,&tls,err,errcap)!=0){ sock_closefd(fd); return 0; }
    }
    if(!hsend(tls,fd,req,(size_t)rn,err,errcap)){ tls_free_session(tls); sock_closefd(fd); return 0; }
    if(body && bodylen>0){
        if(!hsend(tls,fd,body,(size_t)bodylen,err,errcap)){ tls_free_session(tls); sock_closefd(fd); return 0; }
    }
    size_t cap=16384, len=0;
    char *resp=(char*)malloc(cap);
    if(!resp){ tls_free_session(tls); sock_closefd(fd); snprintf(err,errcap,"out of memory"); return 0; }
    for(;;){
        if(len+4096>cap){ cap*=2; char *np=(char*)realloc(resp,cap); if(!np){ free(resp); tls_free_session(tls); sock_closefd(fd); snprintf(err,errcap,"out of memory"); return 0; } resp=np; }
        int n;
        if(tls) n=tls_recv(tls,fd,resp+len,4096);
#if defined(_WIN32)
        else n=recv(fd,resp+len,4096,0);
#else
        else n=(int)recv(fd,resp+len,4096,0);
#endif
        if(n>0){ len+=(size_t)n; continue; }
        break;
    }
    tls_free_session(tls);
    sock_closefd(fd);
    size_t hs=0;
    while(hs+3<len && !(resp[hs]=='\r'&&resp[hs+1]=='\n'&&resp[hs+2]=='\r'&&resp[hs+3]=='\n')) hs++;
    if(hs+3>=len){ free(resp); snprintf(err,errcap,"http: bad response"); return 0; }
    size_t hlen=hs, blen=len-(hs+4);
    char *bpart=resp+hs+4;
    *out_code=http_status(resp,hlen);
    if(http_has_chunked(resp,hlen)) blen=http_dechunk(bpart,blen);
    char *out=(char*)malloc(blen+1);
    if(!out){ free(resp); snprintf(err,errcap,"out of memory"); return 0; }
    memcpy(out,bpart,blen); out[blen]=0;
    free(resp);
    *out_body=out; *out_len=blen;
    return 1;
}
/* WS client (RFC6455): masked, ping auto, frags reassembled. */
static unsigned ws_rotl(unsigned x,int n){ return (x<<n)|(x>>(32-n)); }
static void ws_sha1(const unsigned char *msg,size_t len,unsigned char out[20]){
    unsigned h0=0x67452301,h1=0xEFCDAB89,h2=0x98BADCFE,h3=0x10325476,h4=0xC3D2E1F0;
    unsigned long long bitlen=(unsigned long long)len*8;
    size_t newlen=len+1;
    while(newlen%64!=56) newlen++;
    unsigned char *m=(unsigned char*)malloc(newlen+8);
    if(!m){ memset(out,0,20); return; }
    memcpy(m,msg,len); m[len]=0x80;
    memset(m+len+1,0,newlen-len-1);
    for(int i=0;i<8;i++) m[newlen+i]=(unsigned char)(bitlen>>(56-8*i));
    newlen+=8;
    for(size_t off=0;off<newlen;off+=64){
        unsigned w[80];
        for(int i=0;i<16;i++)
            w[i]=((unsigned)m[off+4*i]<<24)|((unsigned)m[off+4*i+1]<<16)|
                 ((unsigned)m[off+4*i+2]<<8)|(unsigned)m[off+4*i+3];
        for(int i=16;i<80;i++)
            w[i]=ws_rotl(w[i-3]^w[i-8]^w[i-14]^w[i-16],1);
        unsigned a=h0,b=h1,c=h2,d=h3,e=h4;
        for(int i=0;i<80;i++){
            unsigned f,k;
            if(i<20){ f=(b&c)|((~b)&d); k=0x5A827999; }
            else if(i<40){ f=b^c^d; k=0x6ED9EBA1; }
            else if(i<60){ f=(b&c)|(b&d)|(c&d); k=0x8F1BBCDC; }
            else { f=b^c^d; k=0xCA62C1D6; }
            unsigned t=ws_rotl(a,5)+f+e+k+w[i];
            e=d; d=c; c=ws_rotl(b,30); b=a; a=t;
        }
        h0+=a; h1+=b; h2+=c; h3+=d; h4+=e;
    }
    free(m);
    unsigned hs[5]={h0,h1,h2,h3,h4};
    for(int i=0;i<5;i++){
        out[4*i]=(unsigned char)(hs[i]>>24); out[4*i+1]=(unsigned char)(hs[i]>>16);
        out[4*i+2]=(unsigned char)(hs[i]>>8); out[4*i+3]=(unsigned char)hs[i];
    }
}
static void ws_b64(const unsigned char *in,size_t n,char *out){
    static const char *A="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t i=0,o=0;
    while(i+3<=n){ out[o++]=A[in[i]>>2]; out[o++]=A[((in[i]&3)<<4)|(in[i+1]>>4)];
        out[o++]=A[((in[i+1]&15)<<2)|(in[i+2]>>6)]; out[o++]=A[in[i+2]&63]; i+=3; }
    if(i<n){ out[o++]=A[in[i]>>2];
        if(i+1<n){ out[o++]=A[((in[i]&3)<<4)|(in[i+1]>>4)]; out[o++]=A[(in[i+1]&15)<<2]; }
        else { out[o++]=A[(in[i]&3)<<4]; out[o++]='='; }
        out[o++]='=';
        if(i+1>=n) out[o-2]='=';
    }
    out[o]=0;
}
/* send masked text frame (blocking). */
static int ws_send_frame(TLSSession *tls,sock_t fd,const char *p,size_t n,
                         char *err,size_t errcap){
    unsigned char h[10]; size_t hl=2;
    h[0]=0x81;   /* FIN + text */
    unsigned char mask[4];
    unsigned rnd;
#if defined(_WIN32)
rand_s(&rnd);
rnd=rnd*2654435761u ^ (unsigned)luc_now();
#else
rnd=(unsigned)rand()*2654435761u ^ (unsigned)luc_now();
#endif
    mask[0]=(unsigned char)(rnd>>24); mask[1]=(unsigned char)(rnd>>16);
    mask[2]=(unsigned char)(rnd>>8); mask[3]=(unsigned char)rnd;
    if(n<126){ h[1]=(unsigned char)(0x80|n); }
    else if(n<65536){ h[1]=0x80|126; h[2]=(unsigned char)(n>>8); h[3]=(unsigned char)(n&255); hl=4; }
    else return 0;   /* >64K split by callers */
    char *frame=(char*)malloc(hl+4+n);
    if(!frame) return 0;
    memcpy(frame,h,hl); memcpy(frame+hl,mask,4);
    for(size_t i=0;i<n;i++) frame[hl+4+i]=p[i]^mask[i&3];
    int ok=hsend(tls,fd,frame,hl+4+n,err,errcap);
    free(frame);
    return ok;
}
/* pull one message: 1 ready, 0 need data, -1 fatal, -2 close. */
/* hexdump when LUC_WSDEBUG set */
static void ws_debug_dump(Socket *s,const char *why){
    if(!getenv("LUC_WSDEBUG")) return;
    fprintf(stderr,"ws-debug [%s] rlen=%d head:",why,(int)s->rlen);
    size_t n=s->rlen>48?48:s->rlen;
    for(size_t i=0;i<n;i++) fprintf(stderr," %02x",(unsigned char)s->rbuf[i]);
    fprintf(stderr,"\n");
}
static int ws_pull_message(Socket *s,sock_t fd,void *tlsv,char **outp,size_t *outn,
                           size_t maxmsg,char *err,size_t errcap){
    TLSSession *tls=(TLSSession*)tlsv;
    for(;;){
        if(s->rlen<2) return 0;
        unsigned char *b=(unsigned char*)s->rbuf;
        int fin=(b[0]&0x80)!=0, op=b[0]&0x0F;
        if(b[1]&0x80){ snprintf(err,errcap,"ws: server sent masked frame"); ws_debug_dump(s,"masked"); return -1; }
        unsigned long long pay=b[1]&0x7F;
        size_t hlen=2;
        if(pay==126){
            if(s->rlen<4) return 0;
            pay=((unsigned long long)b[2]<<8)|b[3]; hlen=4;
        } else if(pay==127){
            if(s->rlen<10) return 0;
            pay=0;
            for(int i=0;i<8;i++) pay=(pay<<8)|b[2+i];
            hlen=10;
            if(pay>16*1024*1024){ snprintf(err,errcap,"ws: frame too large"); return -1; }
        }
        if(op>=0x8 && (!fin || pay>125)){
            snprintf(err,errcap,"ws: bad control frame"); ws_debug_dump(s,"badctl"); return -1;
        }
        if((unsigned long long)(s->rlen-hlen)<pay) return 0;  /* partial */
        const char *payload=(const char*)(b+hlen);
        if(op==0x8){   /* close frame */
            if(pay>=2){
                int code=((unsigned char)payload[0]<<8)|(unsigned char)payload[1];
                size_t rlen=(size_t)pay-2;
                if(rlen>120) rlen=120;
                if(rlen>0) snprintf(err,errcap,"ws closed (%d) %.*s",code,(int)rlen,payload+2);
                else snprintf(err,errcap,"ws closed (%d)",code);
            } else snprintf(err,errcap,"ws closed");
            memmove(s->rbuf,s->rbuf+hlen+(size_t)pay,s->rlen-hlen-(size_t)pay);
            s->rlen-=hlen+(size_t)pay;
            return -2;
        }
        if(op==0x9){   /* ping->pong */
            unsigned char pong[130]; size_t pl=pay>125?125:(size_t)pay;
            pong[0]=0x8A; pong[1]=(unsigned char)(0x80|pl);
            unsigned char mk[4]={0x12,0x34,0x56,0x78};
            memcpy(pong+2,mk,4);
            for(size_t i=0;i<pl;i++) pong[6+i]=payload[i]^mk[i&3];
            if(tls) tls_send(tls,fd,(const char*)pong,6+pl);
            else send(fd,(const char*)pong,(int)(6+pl),0);
            memmove(s->rbuf,s->rbuf+hlen+(size_t)pay,s->rlen-hlen-(size_t)pay);
            s->rlen-=hlen+(size_t)pay;
            continue;
        }
        if(op==0xA){   /* pong: drop */
            memmove(s->rbuf,s->rbuf+hlen+(size_t)pay,s->rlen-hlen-(size_t)pay);
            s->rlen-=hlen+(size_t)pay;
            continue;
        }
        if(op!=0x0 && op!=0x1 && op!=0x2){
            snprintf(err,errcap,"ws: bad opcode %d",op); ws_debug_dump(s,"badop"); return -1;
        }
        /* append fragment */
        if(s->fraglen+(size_t)pay>maxmsg){ snprintf(err,errcap,"ws: message too large"); return -1; }
        if(s->fraglen+(size_t)pay>s->fragcap){
            size_t nc=s->fragcap?s->fragcap*2:4096;
            while(nc<s->fraglen+(size_t)pay) nc*=2;
            char *np=(char*)realloc(s->frag,nc);
            if(!np){ snprintf(err,errcap,"out of memory"); return -1; }
            s->frag=np; s->fragcap=nc;
        }
        memcpy(s->frag+s->fraglen,payload,(size_t)pay);
        s->fraglen+=(size_t)pay;
        memmove(s->rbuf,s->rbuf+hlen+(size_t)pay,s->rlen-hlen-(size_t)pay);
        s->rlen-=hlen+(size_t)pay;
        if(fin){
            *outp=s->frag; *outn=s->fraglen;
            s->frag=NULL; s->fraglen=s->fragcap=0;
            return 1;
        }
    }
}
/* build masked frame; caller frees. 0 ok. */
static int ws_build_frame(const char *p,size_t n,char **out,size_t *outlen){
    if(n>65535) return -1;
    size_t hl=n<126?2:4;
    char *f=(char*)malloc(hl+4+n);
    if(!f) return -1;
    unsigned char mask[4];
    unsigned rnd;
#if defined(_WIN32)
rand_s(&rnd);
rnd=rnd*2654435761u ^ (unsigned)luc_now();
#else
rnd=(unsigned)rand()*2654435761u ^ (unsigned)luc_now();
#endif
    mask[0]=(unsigned char)(rnd>>24); mask[1]=(unsigned char)(rnd>>16);
    mask[2]=(unsigned char)(rnd>>8); mask[3]=(unsigned char)rnd;
    f[0]=(char)0x81;
    if(n<126){ f[1]=(char)(0x80|n); }
    else { f[1]=(char)(0x80|126); f[2]=(char)(n>>8); f[3]=(char)(n&255); }
    memcpy(f+hl,mask,4);
    for(size_t i=0;i<n;i++) f[hl+4+i]=p[i]^mask[i&3];
    *out=f; *outlen=hl+4+n;
    return 0;
}
/* fill rbuf once: 1 data, 0 none, -1 dead. */
static int ws_fill(Socket *s,sock_t fd,void *tlsv){
    if(s->rlen+4096>s->rcap){
        size_t nc=s->rcap?s->rcap*2:16384;
        while(nc<s->rlen+4096) nc*=2;
        char *np=(char*)realloc(s->rbuf,nc);
        if(!np) return -1;
        s->rbuf=np; s->rcap=nc;
    }
    TLSSession *tls=(TLSSession*)tlsv;
    int n;
    int rl0=(int)s->rlen;
    if(tls){
        n=tls_recv(tls,fd,s->rbuf+s->rlen,4096);
        if(n==-2) return 0;
        if(n==0) return -1;
    } else {
#if defined(_WIN32)
        n=recv(fd,s->rbuf+s->rlen,4096,0);
#else
        n=(int)recv(fd,s->rbuf+s->rlen,4096,0);
#endif
        if(n==0) return -1;
        if(n<0) return sock_wouldblock()?0:-1;
    }
    if(n<0) return -1;
    if(n>0) s->rlen+=(size_t)n;
    if(getenv("LUC_TLSDEBUG")) fprintf(stderr,"tlsfill: n=%d rlen=%d->%d\n",n,rl0,(int)s->rlen);
    return n>0?1:0;
}
LFN(f_net_ws_connect){
    Str *u=checkstr(L,base,nargs,0,"ws_connect");
    double timeout=nargs>=2?checknum(L,base,nargs,1,"ws_connect"):10;
    char *url=(char*)malloc((size_t)u->len+1);
    if(!url) luc_error("net: out of memory");
    memcpy(url,u->s,(size_t)u->len); url[u->len]=0;
    char err[192]; err[0]=0;
    const char *p=url;
    int iswss=0;
    if(strncmp(p,"ws://",5)==0) p+=5;
    else if(strncmp(p,"wss://",6)==0){ p+=6; iswss=1; }
    else { snprintf(err,sizeof err,"bad url (need ws(s)://host/path)"); goto failurl; }
    {
        const char *slash=strchr(p,'/');
        const char *hostend=slash?slash:p+strlen(p);
        char host[256]; int port=iswss?443:80;
        const char *colon=strchr(p,':');
        if(colon && colon<hostend){
            size_t hl=(size_t)(colon-p);
            if(hl>=sizeof host) hl=sizeof host-1;
            memcpy(host,p,hl); host[hl]=0;
            port=atoi(colon+1); if(port<=0||port>65535) port=iswss?443:80;
        } else {
            size_t hl=(size_t)(hostend-p);
            if(hl>=sizeof host) hl=sizeof host-1;
            memcpy(host,p,hl); host[hl]=0;
        }
        const char *path=slash?slash:"/";
        sock_t fd=net_connect_to(host,port,timeout,err,sizeof err);
        if(fd==SOCK_INVALID) goto failurl;
        sock_set_blocking(fd,1);
        sock_set_timeout(fd,1,30); sock_set_timeout(fd,0,30);
        TLSSession *tls=NULL;
        if(iswss){
            if(tls_connect_fd(fd,host,&tls,err,sizeof err)!=0){ sock_closefd(fd); goto failurl; }
        }
        /* handshake */
        unsigned char nonce[16];
        for(int i=0;i<16;i++){ unsigned int _r;
#if defined(_WIN32)
            rand_s(&_r);
#else
            _r=(unsigned int)rand();
#endif
            nonce[i]=(unsigned char)(_r&255); }
        char key[32]; ws_b64(nonce,16,key);
        char hs[1024];
        int hn=snprintf(hs,sizeof hs,
            "GET %s HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n",
            path,host,key);
        if(hn<=0||hn>=(int)sizeof hs-1){ snprintf(err,sizeof err,"url too long"); tls_free_session(tls); sock_closefd(fd); goto failurl; }
        if(!hsend(tls,fd,hs,(size_t)hn,err,sizeof err)){ tls_free_session(tls); sock_closefd(fd); goto failurl; }
        char resp[4096]; size_t rlen=0;
        int got101=0;
        for(;;){
            int n;
            if(tls) n=tls_recv(tls,fd,resp+rlen,sizeof resp-rlen-1);
#if defined(_WIN32)
            else n=recv(fd,resp+rlen,(int)(sizeof resp-rlen-1),0);
#else
            else n=(int)recv(fd,resp+rlen,sizeof resp-rlen-1,0);
#endif
            if(n<=0) break;
            rlen+=(size_t)n;
            resp[rlen]=0;
            if(strstr(resp,"\r\n\r\n")){ got101=strstr(resp," 101 ")!=NULL; break; }
            if(rlen>sizeof resp-512) break;
        }
        if(!got101){ snprintf(err,sizeof err,"ws: handshake rejected"); tls_free_session(tls); sock_closefd(fd); goto failurl; }
        /* verify Sec-WebSocket-Accept */
        {
            char combo[128]; unsigned char digest[20]; char expect[32];
            snprintf(combo,sizeof combo,"%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11",key);
            ws_sha1((unsigned char*)combo,strlen(combo),digest);
            ws_b64(digest,20,expect);
            if(!strstr(resp,expect)){ snprintf(err,sizeof err,"ws: bad accept key"); tls_free_session(tls); sock_closefd(fd); goto failurl; }
        }
        sock_set_blocking(fd,0);
        Socket *s=sock_wrap(fd,0);
        s->isws=1; s->tlsctx=tls;
        free(url);
        RET(0,mkobj(LT_SOCKET,s)); return 1;
    }
failurl:
    free(url);
    RET(0,NIL); RET(1,cstrv(err)); return 2;
}
LFN(f_net_get){
    Str *u=checkstr(L,base,nargs,0,"get");
    Str *h=nargs>=2&&AR(1).t!=LT_NIL?checkstr(L,base,nargs,1,"get"):NULL;
    char *url=(char*)malloc((size_t)u->len+1);
    if(!url) luc_error("net: out of memory");
    memcpy(url,u->s,(size_t)u->len); url[u->len]=0;
    char *hdrs=NULL;
    if(h){ hdrs=(char*)malloc((size_t)h->len+1); if(hdrs){ memcpy(hdrs,h->s,(size_t)h->len); hdrs[h->len]=0; } }
    char err[192]; err[0]=0;
    char *body=NULL; size_t blen=0; int code=0;
    int ok=net_http(url,"GET",NULL,0,NULL,hdrs,&body,&blen,&code,err,sizeof err);
    free(url); free(hdrs);
    if(!ok){ RET(0,NIL); RET(1,cstrv(err)); return 2; }
    Value v=strv(body,blen); free(body);
    RET(0,v); RET(1,mknum((double)code)); return 2;
}
LFN(f_net_post){
    Str *u=checkstr(L,base,nargs,0,"post");
    Str *b=(nargs>=2&&AR(1).t!=LT_NIL)?checkstr(L,base,nargs,1,"post"):NULL;
    Str *ct=(nargs>=3&&AR(2).t!=LT_NIL)?checkstr(L,base,nargs,2,"post"):NULL;
    Str *hd=(nargs>=4&&AR(3).t!=LT_NIL)?checkstr(L,base,nargs,3,"post"):NULL;
    char *url=(char*)malloc((size_t)u->len+1);
    if(!url) luc_error("net: out of memory");
    memcpy(url,u->s,(size_t)u->len); url[u->len]=0;
    char err[192]; err[0]=0;
    char *rbody=NULL; size_t rlen=0; int code=0;
    char *hdrs=NULL;
    if(hd){ hdrs=(char*)malloc((size_t)hd->len+1); if(hdrs){ memcpy(hdrs,hd->s,(size_t)hd->len); hdrs[hd->len]=0; } }
    int ok=net_http(url,"POST",b?b->s:NULL,b?(int)b->len:0,ct?ct->s:NULL,hdrs,
                    &rbody,&rlen,&code,err,sizeof err);
    free(url); free(hdrs);
    if(!ok){ RET(0,NIL); RET(1,cstrv(err)); return 2; }
    Value v=strv(rbody,rlen); free(rbody);
    RET(0,v); RET(1,mknum((double)code)); return 2;
}
LFN(f_net_request){
    Str *m=checkstr(L,base,nargs,0,"request");
    Str *u=checkstr(L,base,nargs,1,"request");
    Str *b=(nargs>=3&&AR(2).t!=LT_NIL)?checkstr(L,base,nargs,2,"request"):NULL;
    Str *ct=(nargs>=4&&AR(3).t!=LT_NIL)?checkstr(L,base,nargs,3,"request"):NULL;
    Str *hd=(nargs>=5&&AR(4).t!=LT_NIL)?checkstr(L,base,nargs,4,"request"):NULL;
    if(m->len<=0) luc_error("request: method must not be empty");
    for(int i=0;i<m->len;i++)
        if(m->s[i]<'A'||m->s[i]>'Z')
            luc_error("request: method must contain uppercase letters only");
    char *method=(char*)malloc((size_t)m->len+1);
    char *url=(char*)malloc((size_t)u->len+1);
    if(!method||!url){ free(method); free(url); luc_error("net: out of memory"); }
    memcpy(method,m->s,(size_t)m->len); method[m->len]=0;
    memcpy(url,u->s,(size_t)u->len); url[u->len]=0;
    char *hdrs=NULL;
    if(hd){
        hdrs=(char*)malloc((size_t)hd->len+1);
        if(!hdrs){ free(method); free(url); luc_error("net: out of memory"); }
        memcpy(hdrs,hd->s,(size_t)hd->len); hdrs[hd->len]=0;
    }
    char err[192]; err[0]=0;
    char *rbody=NULL; size_t rlen=0; int code=0;
    int ok=net_http(url,method,b?b->s:NULL,b?(int)b->len:0,ct?ct->s:NULL,hdrs,
                    &rbody,&rlen,&code,err,sizeof err);
    free(method); free(url); free(hdrs);
    if(!ok){ RET(0,NIL); RET(1,cstrv(err)); return 2; }
    Value v=strv(rbody,rlen); free(rbody);
    RET(0,v); RET(1,mknum((double)code)); return 2;
}
/* LUC retry wraps raw tries (yields via task.wait). */
static const char *net_methods_src =
"return function(raw_recv, raw_accept)\n"
"  create methods = {}\n"
"  methods.recv = function(s, max, timeout)\n"
"    create t0 = os.clock()\n"
"    while true do\n"
"      create m, e = raw_recv(s, max)\n"
"      if m != nil then return m end\n"
"      if e != nil then return nil, e end\n"
"      if timeout != nil and os.clock() - t0 >= timeout then return nil, \"timeout\" end\n"
"      task.wait(0.01)\n"
"    end\n"
"  end\n"
"  methods.accept = function(s, timeout)\n"
"    create t0 = os.clock()\n"
"    while true do\n"
"      create c = raw_accept(s)\n"
"      if c != nil then return c end\n"
"      if timeout != nil and os.clock() - t0 >= timeout then return nil, \"timeout\" end\n"
"      task.wait(0.01)\n"
"    end\n"
"  end\n"
"  return methods\n"
"end\n";
static int net_methods_built=0;
static void net_build_methods(LucState *L){
    if(net_methods_built) return;
    net_methods_built=1;
    Closure *cl=luc_compile(net_methods_src,(int)strlen(net_methods_src),"net methods");
    int sc=L->top;
    ensure_stack(L,sc+16);
    L->stack[sc]=mkobj(LT_FUNC,cl);
    L->top=sc+1;
    vm_call(L,sc,0,1);             /* outer->factory */
    L->stack[sc+1]=mkobj(LT_CFUNC,cfunc_new(f_sock_recv_try,"__recv_try",0));
    L->stack[sc+2]=mkobj(LT_CFUNC,cfunc_new(f_sock_accept_try,"__accept_try",0));
    L->top=sc+3;
    vm_call(L,sc,2,1);             /* inner->methods */
    Value methods=L->stack[sc];
    if(methods.t!=LT_TABLE) luc_error("net: internal error building methods");
    L->top=sc+3;   /* keep rooted */
    tab_set(V.socklib,cstrv("__recv_try"),L->stack[sc+1]);
    tab_set(V.socklib,cstrv("__accept_try"),L->stack[sc+2]);
    tab_set(V.socklib,cstrv("recv"),tab_get(AS_TAB(methods),cstrv("recv")));
    tab_set(V.socklib,cstrv("accept"),tab_get(AS_TAB(methods),cstrv("accept")));
    L->top=sc;
}
Value lucL_net_module(LucState *L){
    net_startup();
    Table *t=tab_new(0);
    tab_set(t,cstrv("connect"),mkobj(LT_CFUNC,cfunc_new(f_net_connect,"connect",0)));
    tab_set(t,cstrv("serve"),mkobj(LT_CFUNC,cfunc_new(f_net_serve,"serve",0)));
    tab_set(t,cstrv("get"),mkobj(LT_CFUNC,cfunc_new(f_net_get,"get",0)));
    tab_set(t,cstrv("post"),mkobj(LT_CFUNC,cfunc_new(f_net_post,"post",0)));
    tab_set(t,cstrv("request"),mkobj(LT_CFUNC,cfunc_new(f_net_request,"request",0)));
    tab_set(t,cstrv("ws_connect"),mkobj(LT_CFUNC,cfunc_new(f_net_ws_connect,"ws_connect",0)));
    tab_set(t,cstrv("raw_recv"),mkobj(LT_CFUNC,cfunc_new(f_sock_recv_try,"raw_recv",0)));
    tab_set(t,cstrv("raw_accept"),mkobj(LT_CFUNC,cfunc_new(f_sock_accept_try,"raw_accept",0)));
    net_build_methods(L);
    return mkobj(LT_TABLE,t);
}
void lucL_open_net(void){
    net_startup();
    V.socklib=tab_new(0);
    reg(V.socklib,"send",f_sock_send); reg(V.socklib,"close",f_sock_close);
}

#include "luc_nums.c"
#include "luc_ffi.c"
