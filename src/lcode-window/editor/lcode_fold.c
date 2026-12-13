/* Code folding for every language: a line whose next non-blank line is indented
   deeper opens a block (function, if, for, class, {, a YAML key...). The gutter shows
   an arrow there like the explorer's folders: click it, or press Ctrl+Enter / F9 on the
   line, to hide the block; the closing line (end, }, ...) stays visible.
   The folded flag lives on the header line itself (EdLine.fold), so inserting or
   deleting lines above keeps folds on the right lines. */

static int ed_fold_indent(const EdLine *l,int *blank){
    size_t k=0; int w=0;
    while(k<l->len&&(l->b[k]==' '||l->b[k]=='\t')){ w+=(l->b[k]=='\t')?4-(w%4):1; k++; }
    *blank=(k==l->len);
    return w;
}
/* Does line h open an indented block? */
static int ed_foldable(Editor *e,size_t h){
    int b, ind, bi; size_t i;
    if(h>=e->n) return 0;
    ind=ed_fold_indent(&e->ln[h],&b);
    if(b) return 0;
    for(i=h+1;i<e->n&&i<h+400;i++){
        int li=ed_fold_indent(&e->ln[i],&bi);
        if(bi) continue;
        return li>ind;
    }
    return 0;
}
/* Last line hidden by folding h (h itself when it is not a block) */
static size_t ed_fold_end(Editor *e,size_t h){
    int b, ind, bi; size_t i, last=h;
    if(h>=e->n) return h;
    ind=ed_fold_indent(&e->ln[h],&b);
    if(b) return h;
    for(i=h+1;i<e->n;i++){
        int li=ed_fold_indent(&e->ln[i],&bi);
        if(bi) continue;
        if(li<=ind) break;
        last=i;
    }
    return last;
}
/* Outermost folded line hiding li, or (size_t)-1 when li is visible */
static size_t ed_fold_owner(Editor *e,size_t li){
    size_t i, own=(size_t)-1; int b, minind, bi;
    if(!e->fold_any||li==0||li>=e->n) return own;
    minind=ed_fold_indent(&e->ln[li],&b);
    if(b) minind=1<<30;
    if(minind==0) return own;                         /* top level: nothing encloses it */
    for(i=li;i-->0;){
        int ind=ed_fold_indent(&e->ln[i],&bi);
        if(bi||ind>=minind) continue;
        minind=ind;                                   /* i is an enclosing block header */
        if(e->ln[i].fold&&ed_fold_end(e,i)>=li) own=i;
        if(ind==0) break;
    }
    return own;
}
static size_t ed_vis_head(Editor *e,size_t li){
    size_t o=ed_fold_owner(e,li);
    return o==(size_t)-1?li:o;
}
static size_t ed_vis_next(Editor *e,size_t li){
    if(li<e->n&&e->ln[li].fold) return ed_fold_end(e,li)+1;
    return li+1;
}
static size_t ed_vis_prev(Editor *e,size_t li){
    if(li==0) return 0;
    return e->fold_any?ed_vis_head(e,li-1):li-1;
}
/* Unfold whatever hides li (search hit, goto, undo...) */
static void ed_fold_reveal(Editor *e,size_t li){
    size_t o;
    while((o=ed_fold_owner(e,li))!=(size_t)-1) e->ln[o].fold=0;
}
static void ed_fold_set(Editor *e,size_t h,int on){
    if(h>=e->n) return;
    if(on&&!ed_foldable(e,h)) return;
    e->ln[h].fold=(unsigned char)(on?1:0);
    if(on) e->fold_any=1;
    if(on&&e->cy>h&&e->cy<=ed_fold_end(e,h)){ e->cy=h; e->cx=e->ln[h].len; e->sel_on=0; }
}
/* Ctrl+Enter / F9 / gutter click: toggle the block on this line, or the one around it */
static void ed_fold_toggle(Editor *e,size_t li){
    size_t h=li; int b, ind, bi;
    if(li>=e->n) return;
    if(e->ln[li].fold){ e->ln[li].fold=0; snprintf(e->status,sizeof e->status,"unfolded line %d",(int)li+1); return; }
    if(!ed_foldable(e,li)){   /* inside a block: fold its header */
        ind=ed_fold_indent(&e->ln[li],&b);
        if(b) ind=1<<30;
        for(h=li;h-->0;){
            int hi=ed_fold_indent(&e->ln[h],&bi);
            if(!bi&&hi<ind) break;
        }
        if(h==(size_t)-1||!ed_foldable(e,h)){ snprintf(e->status,sizeof e->status,"nothing to fold here"); return; }
    }
    ed_fold_set(e,h,1);
    snprintf(e->status,sizeof e->status,"folded %d line(s)",(int)(ed_fold_end(e,h)-h));
}
static void ed_fold_all(Editor *e,int on){
    size_t i; int n=0;
    for(i=0;i<e->n;i++){
        if(on){
            int b; if(ed_fold_indent(&e->ln[i],&b)==0&&!b&&ed_foldable(e,i)){ e->ln[i].fold=1; n++; }
        } else if(e->ln[i].fold){ e->ln[i].fold=0; n++; }
    }
    if(on&&n){ e->fold_any=1; ed_fold_reveal(e,e->cy); e->cy=ed_vis_head(e,e->cy); }
    if(!on) e->fold_any=0;
    snprintf(e->status,sizeof e->status,"%s %d block(s)",on?"folded":"unfolded",n);
}
/* n visible lines from li (negative = up) */
static size_t ed_vis_step(Editor *e,size_t li,long n){
    while(n>0&&li+1<e->n){ size_t nx=ed_vis_next(e,li); if(nx>=e->n) break; li=nx; n--; }
    while(n<0&&li>0){ li=ed_vis_prev(e,li); n++; }
    return li;
}

/* Row on screen (0 = first code row) of buffer line li, or -1 when not drawn */
static int ed_screen_row(Editor *e,size_t li){
    int r;
    if(!e->fold_any){
        if(li<e->top) return -1;
        r=(int)(li-e->top);
        return r<e->rowmap_n||e->rowmap_n==0?r:-1;
    }
    for(r=0;r<e->rowmap_n;r++) if(e->rowmap[r]==li) return r;
    return -1;
}

