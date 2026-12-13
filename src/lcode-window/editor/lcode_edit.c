/* Editing commands on top of the buffer: forward delete, word motion, page motion,
   block indent/outdent, line comments, duplicate/move/delete lines, go to line.
   Every command pushes one undo step first, so each is undone in one Ctrl+Z. */

static void ed_mark_edit(Editor *e){
    e->dirty=1; ed_note_edit(e); e->diag_pending=1; e->recovery_pending=1; e->status[0]=0;
}
static int ed_readonly(Editor *e){
    if(e->is_binary){ snprintf(e->status,sizeof e->status,"binary file is read-only"); return 1; }
    if(!e->path[0]){ snprintf(e->status,sizeof e->status,"open a file from the left first"); return 1; }
    return 0;
}

/* Shift+motion starts or extends the selection; a plain motion drops it */
static void ed_sel_begin(Editor *e,int shift){
    if(shift){ if(!e->sel_on){ e->sel_on=1; e->sel_ay=e->cy; e->sel_ax=e->cx; } }
    else e->sel_on=0;
}

/* ---- vertical motion keeps the display column it started from ---- */
static void ed_goal_fix(Editor *e){
    if(!e->goal_ok){ e->goal_col=ed_dcol(e); e->goal_ok=1; }
}
static void ed_goal_apply(Editor *e){
    EdLine *l=&e->ln[e->cy];
    e->cx=ed_byte_at(l->b,l->len,e->goal_col);
}
static void ed_vmove(Editor *e,long dy){
    long ny;
    ed_clamp(e);
    ed_goal_fix(e);
    if(e->fold_any){ e->cy=ed_vis_step(e,e->cy,dy); ed_goal_apply(e); return; }
    ny=(long)e->cy+dy;
    if(ny<0) ny=0;
    if(ny>=(long)e->n) ny=(long)e->n-1;
    e->cy=(size_t)ny;
    ed_goal_apply(e);
}
static void ed_page(Editor *e,int dir){
    long rows=(long)ed_crows(e->vh>3?e->vh:24,e);
    long step=rows>2?rows-1:1;
    long nt=(long)e->top+dir*step, maxtop=(long)e->n-rows;
    ed_vmove(e,dir*step);
    if(maxtop<0) maxtop=0;
    if(nt<0) nt=0;
    if(nt>maxtop) nt=maxtop;
    e->top=(size_t)nt;
}

/* Home toggles between the first non-blank character and column 0 */
static void ed_smart_home(Editor *e){
    EdLine *l=&e->ln[e->cy]; size_t k=0;
    while(k<l->len&&(l->b[k]==' '||l->b[k]=='\t')) k++;
    e->cx=(e->cx==k)?0:k;
}

/* ---- word motion: identifiers (UTF-8 included), punctuation, blanks ---- */
static int ed_wclass(unsigned char c){
    if(c==' '||c=='\t') return 0;
    if((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c>=0x80) return 1;
    return 2;
}
static void ed_word_left(Editor *e){
    EdLine *l; size_t k; int c;
    ed_clamp(e);
    if(e->cx==0){ if(e->cy>0){ e->cy--; e->cx=e->ln[e->cy].len; } return; }
    l=&e->ln[e->cy]; k=e->cx;
    while(k>0&&ed_wclass((unsigned char)l->b[k-1])==0) k--;
    if(k>0){ c=ed_wclass((unsigned char)l->b[k-1]); while(k>0&&ed_wclass((unsigned char)l->b[k-1])==c) k--; }
    e->cx=k;
}
static void ed_word_right(Editor *e){
    EdLine *l; size_t k; int c;
    ed_clamp(e);
    l=&e->ln[e->cy];
    if(e->cx>=l->len){ if(e->cy+1<e->n){ e->cy++; e->cx=0; } return; }
    k=e->cx; c=ed_wclass((unsigned char)l->b[k]);
    if(c) while(k<l->len&&ed_wclass((unsigned char)l->b[k])==c) k++;
    while(k<l->len&&ed_wclass((unsigned char)l->b[k])==0) k++;
    e->cx=k;
}

/* ---- deleting forward / by word ---- */
static void ed_delete_fwd(Editor *e){
    EdLine *l;
    ed_clamp(e);
    if(ed_readonly(e)) return;
    ed_undo_push(e,1);
    if(!ed_sel_empty(e)){ ed_sel_delete(e); return; }
    e->sel_on=0;
    l=&e->ln[e->cy];
    if(e->cx<l->len){
        size_t to=e->cx;
        do to++; while(to<l->len&&ed_is_cont((unsigned char)l->b[to]));
        memmove(l->b+e->cx,l->b+to,l->len-to+1);
        l->len-=to-e->cx;
        ed_mark_edit(e);
    } else if(e->cy+1<e->n){
        EdLine *nx=&e->ln[e->cy+1];
        ed_line_reserve(l,nx->len);
        memcpy(l->b+l->len,nx->b?nx->b:"",nx->len); l->len+=nx->len; l->b[l->len]=0;
        free(nx->b);
        memmove(&e->ln[e->cy+1],&e->ln[e->cy+2],(e->n-e->cy-2)*sizeof(EdLine));
        e->n--;
        ed_mark_edit(e);
    }
}
static void ed_delete_word(Editor *e,int forward){
    ed_clamp(e);
    if(ed_readonly(e)) return;
    ed_undo_push(e,0);
    if(ed_sel_empty(e)){
        e->sel_on=1; e->sel_ay=e->cy; e->sel_ax=e->cx;
        if(forward) ed_word_right(e); else ed_word_left(e);
    }
    ed_sel_delete(e);
    e->sel_on=0;
}

/* ---- line ranges: the selected lines, or the cursor line ---- */
static void ed_line_range(Editor *e,size_t *a,size_t *b){
    if(!ed_sel_empty(e)){
        size_t sy,sx,ey,ex;
        ed_sel_norm(e,&sy,&sx,&ey,&ex);
        if(ey>sy&&ex==0) ey--;          /* selection ending at column 0 leaves that line out */
        *a=sy; *b=ey;
    } else { *a=*b=e->cy; }
}
/* Keep cursor and selection anchor on the same text after an edit at (line,col) */
static void ed_col_shift(Editor *e,size_t line,size_t at,long delta){
    if(e->cy==line&&e->cx>=at){
        long v=(long)e->cx+delta; e->cx=v<(long)at?at:(size_t)v;
    }
    if(e->sel_on&&e->sel_ay==line&&e->sel_ax>=at){
        long v=(long)e->sel_ax+delta; e->sel_ax=v<(long)at?at:(size_t)v;
    }
}
static void ed_line_insert_at(Editor *e,size_t y,size_t at,const char *s,size_t m){
    EdLine *l=&e->ln[y];
    ed_line_reserve(l,m);
    memmove(l->b+at+m,l->b+at,l->len-at+1);
    memcpy(l->b+at,s,m); l->len+=m;
    ed_col_shift(e,y,at,(long)m);
}
static void ed_line_remove_at(Editor *e,size_t y,size_t at,size_t m){
    EdLine *l=&e->ln[y];
    if(at+m>l->len) m=l->len-at;
    if(!m) return;
    memmove(l->b+at,l->b+at+m,l->len-at-m+1);
    l->len-=m;
    ed_col_shift(e,y,at+m,-(long)m);
    if(e->cy==y&&e->cx>at&&e->cx<at+m) e->cx=at;
}

/* Tab on a multi-line selection / Shift+Tab: indent or outdent whole lines */
static void ed_indent_lines(Editor *e,int outdent){
    size_t a,b,y; int changed=0;
    ed_clamp(e);
    if(ed_readonly(e)) return;
    ed_line_range(e,&a,&b);
    ed_undo_push(e,0);
    for(y=a;y<=b;y++){
        EdLine *l=&e->ln[y];
        if(outdent){
            size_t k=0;
            if(l->len&&l->b[0]=='\t') k=1;
            else while(k<4&&k<l->len&&l->b[k]==' ') k++;
            if(k){ ed_line_remove_at(e,y,0,k); changed=1; }
        } else if(l->len||a==b){
            ed_line_insert_at(e,y,0,"    ",4); changed=1;
        }
    }
    if(changed) ed_mark_edit(e);
}

/* Line comment marker for the current file type, or NULL */
static const char *ed_comment_mark(Editor *e){
    int lang=ed_lang(e->path);
    if(lang==L_NONE) lang=L_LUC;
    if(ed_is_dash_comment_lang(lang)) return "--";
    if(ed_is_hash_lang(lang)) return "#";
    if(ed_is_slash_comment_lang(lang)) return "//";
    return NULL;
}
/* Ctrl+/ : comment the lines, or uncomment them when all already are */
static void ed_toggle_comment(Editor *e){
    const char *mk=ed_comment_mark(e);
    size_t a,b,y,ml,ind=(size_t)-1; int all=1, any=0;
    ed_clamp(e);
    if(ed_readonly(e)) return;
    if(!mk){ snprintf(e->status,sizeof e->status,"no line comments for this file type"); return; }
    ml=strlen(mk);
    ed_line_range(e,&a,&b);
    for(y=a;y<=b;y++){
        EdLine *l=&e->ln[y]; size_t k=0;
        while(k<l->len&&(l->b[k]==' '||l->b[k]=='\t')) k++;
        if(k==l->len) continue;                      /* blank lines don't vote */
        any=1;
        if(k<ind) ind=k;
        if(l->len-k<ml||memcmp(l->b+k,mk,ml)) all=0;
    }
    if(!any){ all=0; ind=0; for(y=a;y<=b;y++) if(e->ln[y].len<ind) ind=e->ln[y].len; }
    ed_undo_push(e,0);
    for(y=a;y<=b;y++){
        EdLine *l=&e->ln[y]; size_t k=0;
        while(k<l->len&&(l->b[k]==' '||l->b[k]=='\t')) k++;
        if(all){
            size_t m=ml;
            if(k==l->len) continue;
            if(k+m<l->len&&l->b[k+m]==' ') m++;
            ed_line_remove_at(e,y,k,m);
        } else {
            char buf[8];
            if(k==l->len&&any) continue;
            snprintf(buf,sizeof buf,"%s ",mk);
            ed_line_insert_at(e,y,ind<=l->len?ind:l->len,buf,ml+1);
        }
    }
    ed_mark_edit(e);
}

/* Ctrl+D: duplicate the line(s) below; the cursor and selection follow the copy */
static void ed_duplicate_lines(Editor *e){
    size_t a,b,cnt,i;
    ed_clamp(e);
    if(ed_readonly(e)) return;
    ed_line_range(e,&a,&b);
    cnt=b-a+1;
    ed_undo_push(e,0);
    for(i=0;i<cnt;i++){
        EdLine *src, *dst;
        ed_ins_line(e,b+1+i);
        src=&e->ln[a+i]; dst=&e->ln[b+1+i];
        ed_line_reserve(dst,src->len);
        memcpy(dst->b,src->b?src->b:"",src->len); dst->len=src->len; dst->b[dst->len]=0;
    }
    e->cy+=cnt; if(e->sel_on) e->sel_ay+=cnt;
    ed_mark_edit(e);
}

/* Ctrl+Shift+K: delete the line(s) */
static void ed_delete_lines(Editor *e){
    size_t a,b,k;
    ed_clamp(e);
    if(ed_readonly(e)) return;
    ed_line_range(e,&a,&b);
    ed_undo_push(e,0);
    for(k=a;k<=b;k++) free(e->ln[k].b);
    memmove(&e->ln[a],&e->ln[b+1],(e->n-b-1)*sizeof(EdLine));
    e->n-=b-a+1;
    e->sel_on=0;
    if(e->n==0) ed_ins_line(e,0);
    e->cy=a<e->n?a:e->n-1;
    if(e->cx>e->ln[e->cy].len) e->cx=e->ln[e->cy].len;
    ed_mark_edit(e);
}

/* Alt+Up / Alt+Down: move the line(s) past their neighbour */
static void ed_move_lines(Editor *e,int dir){
    size_t a,b;
    EdLine t;
    ed_clamp(e);
    if(ed_readonly(e)) return;
    ed_line_range(e,&a,&b);
    if(dir<0&&a==0) return;
    if(dir>0&&b+1>=e->n) return;
    ed_undo_push(e,0);
    if(dir<0){
        t=e->ln[a-1];
        memmove(&e->ln[a-1],&e->ln[a],(b-a+1)*sizeof(EdLine));
        e->ln[b]=t;
        e->cy--; if(e->sel_on) e->sel_ay--;
    } else {
        t=e->ln[b+1];
        memmove(&e->ln[a+1],&e->ln[a],(b-a+1)*sizeof(EdLine));
        e->ln[a]=t;
        e->cy++; if(e->sel_on) e->sel_ay++;
    }
    ed_mark_edit(e);
}

/* :N / :goto N / Ctrl+G */
static void ed_goto_line(Editor *e,long line){
    if(!e->path[0]){ snprintf(e->status,sizeof e->status,"open a file from the left first"); return; }
    if(line<1) line=1;
    if(line>(long)e->n) line=(long)e->n;
    e->cy=(size_t)(line-1); e->cx=0; e->sel_on=0; e->goal_ok=0;
    { long rows=(long)ed_crows(e->vh>3?e->vh:24,e), t=(long)e->cy-rows/2;
      e->top=t>0?(size_t)t:0; }
    e->view_detached=0; e->focus=0;
    snprintf(e->status,sizeof e->status,"line %ld of %d",line,(int)e->n);
}
static void ed_goto_prompt(Editor *e){
    e->show_panel=1; e->focus=2;
    e->shbuf[0]=':'; e->shbuf[1]=0; e->shlen=e->shcur=1; e->shpos=e->shn;
}
