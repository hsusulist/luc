/* Bottom shell: powershell when present, else COMSPEC (Windows) or /bin/sh; output goes to the log panel */
static void ed_console_raw(void){
    /* Child shells clobber console mode on exit (mouse dies, keys live).
       Re-assert editor mode from whatever is currently set. */
    HANDLE hin=GetStdHandle(STD_INPUT_HANDLE);
    DWORD m=0;
    if(!hin||hin==INVALID_HANDLE_VALUE||!GetConsoleMode(hin,&m)) return;
    SetConsoleMode(hin,(m|ENABLE_MOUSE_INPUT|ENABLE_EXTENDED_FLAGS)
        & ~(DWORD)(ENABLE_LINE_INPUT|ENABLE_ECHO_INPUT|ENABLE_PROCESSED_INPUT|ENABLE_QUICK_EDIT_MODE));
}
static int ed_shell_has_ps(void){
    static int st=-1;
    if(st<0){
        char p[1024];
        st=(SearchPathA(NULL,"powershell.exe",NULL,sizeof p,p,NULL)>0)?1:0;
    }
    return st;
}
static void ed_shell_hist_push(Editor *e,const char *line){
    if(e->shn>=ED_SHHIST){
        memmove(e->shhist[0],e->shhist[1],sizeof e->shhist[0]*(ED_SHHIST-1));
        e->shn=ED_SHHIST-1;
    }
    snprintf(e->shhist[e->shn++],sizeof e->shhist[0],"%s",line);
    e->shpos=e->shn;
}
static void ed_shell_hist_move(Editor *e,int dir){
    if(dir<0){
        if(e->shn<=0) return;
        if(e->shpos>=e->shn) snprintf(e->shdraft,sizeof e->shdraft,"%s",e->shbuf);
        if(e->shpos>0) e->shpos--;
        snprintf(e->shbuf,sizeof e->shbuf,"%s",e->shhist[e->shpos]);
    } else if(e->shpos<e->shn){
        e->shpos++;
        if(e->shpos<e->shn) snprintf(e->shbuf,sizeof e->shbuf,"%s",e->shhist[e->shpos]);
        else snprintf(e->shbuf,sizeof e->shbuf,"%s",e->shdraft);
    }
    e->shlen=strlen(e->shbuf);
    e->shcur=e->shlen;
}
/* Strip ANSI escapes + control junk so child output can't wreck the TUI */
static void ed_sanitize(char *d,size_t cap,const char *s){
    size_t r=0, w=0;
    if(cap==0) return;
    while(s[r]&&w+1<cap){
        unsigned char c=(unsigned char)s[r];
        if(c==0x1B){
            r++;
            if(s[r]=='['){   /* CSI ... final byte */
                r++;
                while(s[r]&&!((s[r]>='@'&&s[r]<='~'))) r++;
                if(s[r]) r++;
            } else if(s[r]==']'){   /* OSC ... BEL or ST */
                r++;
                while(s[r]&&s[r]!='\x07'&&!(s[r]=='\\'&&r>0&&s[r-1]==0x1B)) r++;
                if(s[r]=='\x07') r++;
                else if(s[r]) r++;
            } else if(s[r]) r++;
            continue;
        }
        if(c=='\t'){ if(w+4<cap){ d[w++]=' '; d[w++]=' '; d[w++]=' '; d[w++]=' '; } r++; continue; }
        if(c<32||c==127){ d[w++]='?'; r++; continue; }
        d[w++]=s[r++];
    }
    d[w]=0;
}
/* :commands run inside the shell instead of a subprocess */
/* ---- background commands ------------------------------------------------------
   One command at a time runs in the background (terminal line or F5). Its stdout and
   stderr stream into the log panel from the idle loop, so the editor never freezes on
   a long script, a server, or an endless loop. Ctrl+C in the terminal or Shift+F5 stops
   it, child processes included (a Windows job object / a POSIX process group). */
static int ed_job_running(Editor *e){ return e->job_on; }

static void ed_job_line(Editor *e,const char *raw){
    char clean[600];
    ed_sanitize(clean,sizeof clean,raw);
    ed_log(e,"%s",clean);
    if(e->job_kind==1) ed_diag_parse(e,clean);
    e->job_lines++;
}
static void ed_job_feed(Editor *e,const char *buf,size_t n){
    size_t i;
    for(i=0;i<n;i++){
        char c=buf[i];
        if(c=='\n'||c=='\r'){
            if(c=='\r'&&i+1<n&&buf[i+1]=='\n') i++;
            e->job_part[e->job_partn]=0; ed_job_line(e,e->job_part); e->job_partn=0;
        } else {
            if(e->job_partn+1>=sizeof e->job_part){   /* very long line: wrap it */
                e->job_part[e->job_partn]=0; ed_job_line(e,e->job_part); e->job_partn=0;
            }
            e->job_part[e->job_partn++]=c;
        }
    }
}

#if defined(_WIN32)
static int ed_job_spawn(Editor *e,char *cmd,const char *cwd){
    SECURITY_ATTRIBUTES sa; STARTUPINFOA si; PROCESS_INFORMATION pi;
    HANDLE rd=NULL,wr=NULL,nul;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim;
    memset(&sa,0,sizeof sa); sa.nLength=sizeof sa; sa.bInheritHandle=TRUE;
    if(!CreatePipe(&rd,&wr,&sa,0)) return 0;
    SetHandleInformation(rd,HANDLE_FLAG_INHERIT,0);
    nul=CreateFileA("NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&sa,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    memset(&si,0,sizeof si); si.cb=sizeof si; si.dwFlags=STARTF_USESTDHANDLES|STARTF_USESHOWWINDOW;
    si.wShowWindow=SW_HIDE; si.hStdOutput=wr; si.hStdError=wr; si.hStdInput=nul;
    memset(&pi,0,sizeof pi);
    if(!CreateProcessA(NULL,cmd,NULL,NULL,TRUE,CREATE_NO_WINDOW|CREATE_SUSPENDED,NULL,
                       (cwd&&cwd[0])?cwd:NULL,&si,&pi)){
        CloseHandle(rd); CloseHandle(wr);
        if(nul!=INVALID_HANDLE_VALUE) CloseHandle(nul);
        return 0;
    }
    CloseHandle(wr);
    if(nul!=INVALID_HANDLE_VALUE) CloseHandle(nul);
    e->job_obj=CreateJobObjectA(NULL,NULL);
    if(e->job_obj){
        memset(&lim,0,sizeof lim);
        lim.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(e->job_obj,JobObjectExtendedLimitInformation,&lim,sizeof lim);
        AssignProcessToJobObject(e->job_obj,pi.hProcess);
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    e->job_proc=pi.hProcess; e->job_out=rd;
    return 1;
}
/* Read what is waiting; returns 1 when the pipe is closed (process side done) */
static int ed_job_read(Editor *e){
    char buf[4096]; DWORD avail=0, got=0; int guard=0;
    for(;;){
        if(!PeekNamedPipe(e->job_out,NULL,0,NULL,&avail,NULL)) return 1;   /* broken: writer gone */
        if(!avail) return 0;
        if(!ReadFile(e->job_out,buf,avail<sizeof buf?avail:(DWORD)sizeof buf,&got,NULL)||!got) return 1;
        ed_job_feed(e,buf,got);
        if(++guard>64) return 0;   /* flood: let the editor paint, read more next tick */
    }
}
static int ed_job_exit_code(Editor *e){
    DWORD code=1;
    WaitForSingleObject(e->job_proc,2000);
    GetExitCodeProcess(e->job_proc,&code);
    return (int)code;
}
static void ed_job_close(Editor *e){
    if(e->job_out){ CloseHandle(e->job_out); e->job_out=NULL; }
    if(e->job_proc){ CloseHandle(e->job_proc); e->job_proc=NULL; }
    if(e->job_obj){ CloseHandle(e->job_obj); e->job_obj=NULL; }   /* kills leftovers */
}
static void ed_job_kill(Editor *e){
    if(e->job_obj) TerminateJobObject(e->job_obj,1);
    else if(e->job_proc) TerminateProcess(e->job_proc,1);
}
#else
static int ed_job_spawn(Editor *e,char *cmd,const char *cwd){
    int fd[2]; pid_t pid;
    if(pipe(fd)!=0) return 0;
    pid=fork();
    if(pid<0){ close(fd[0]); close(fd[1]); return 0; }
    if(pid==0){
        int nul=open("/dev/null",O_RDONLY);
        setpgid(0,0);   /* own process group: Stop reaches the whole pipeline */
        if(nul>=0){ dup2(nul,0); close(nul); }
        dup2(fd[1],1); dup2(fd[1],2);
        close(fd[0]); close(fd[1]);
        if(cwd&&*cwd&&chdir(cwd)!=0) _exit(127);
        execl("/bin/sh","sh","-c",cmd,(char*)NULL);
        _exit(127);
    }
    setpgid(pid,pid);
    close(fd[1]);
    fcntl(fd[0],F_SETFL,fcntl(fd[0],F_GETFL)|O_NONBLOCK);
    fcntl(fd[0],F_SETFD,FD_CLOEXEC);
    e->job_pid=(int)pid; e->job_fd=fd[0];
    return 1;
}
static int ed_job_read(Editor *e){
    char buf[4096]; int guard=0;
    for(;;){
        ssize_t got=read(e->job_fd,buf,sizeof buf);
        if(got>0){ ed_job_feed(e,buf,(size_t)got); if(++guard>64) return 0; continue; }
        if(got==0) return 1;
        if(errno==EINTR) continue;
        return (errno==EAGAIN||errno==EWOULDBLOCK)?0:1;
    }
}
static int ed_job_exit_code(Editor *e){
    int st=0, i;
    for(i=0;i<200;i++){
        pid_t r=waitpid((pid_t)e->job_pid,&st,WNOHANG);
        if(r==(pid_t)e->job_pid) return WIFEXITED(st)?WEXITSTATUS(st):128+WTERMSIG(st);
        if(r<0) return 1;
        { struct timespec ts={0,10000000L}; nanosleep(&ts,NULL); }
    }
    kill(-(pid_t)e->job_pid,SIGKILL);
    waitpid((pid_t)e->job_pid,&st,0);
    return 137;
}
static void ed_job_close(Editor *e){
    if(e->job_fd>0){ close(e->job_fd); e->job_fd=0; }
    e->job_pid=0;
}
static void ed_job_kill(Editor *e){
    if(e->job_pid>0) kill(-(pid_t)e->job_pid,e->job_stop_n>1?SIGKILL:SIGTERM);
}
#endif

static void ed_job_finish(Editor *e){
    int rc=ed_job_exit_code(e);
    DWORD ms=GetTickCount()-e->job_t0;
    if(e->job_partn){ e->job_part[e->job_partn]=0; ed_job_line(e,e->job_part); e->job_partn=0; }
    ed_job_close(e);
    e->job_on=0;
    if(e->job_stop_n) ed_log(e,"[stopped after %.1fs]",ms/1000.0);
    else if(rc) ed_log(e,"[exit %d after %.1fs]",rc,ms/1000.0);
    else ed_log(e,"[done in %.1fs]",ms/1000.0);
    ed_console_raw();     /* child shells can leave cooked mode behind */
    ex_refresh_keep(e);   /* the command may have created/deleted files */
    if(e->job_kind==1){
        int errs=e->diag_n;
        e->diag_sel=errs?0:-1;
        snprintf(e->status,sizeof e->status,"run: %d line(s), %d error(s)%s",
            e->job_lines,errs,e->job_stop_n?" (stopped)":rc?" (failed)":"");
    } else if(e->job_stop_n) snprintf(e->status,sizeof e->status,"command stopped");
}
/* Idle tick: pull output; returns 1 when something new should be painted */
static int ed_job_poll(Editor *e){
    int before=e->logn+e->log_head*7, done;
    if(!e->job_on) return 0;
    done=ed_job_read(e);
    if(done){ ed_job_finish(e); return 1; }
    return (e->logn+e->log_head*7)!=before;
}
static void ed_job_stop(Editor *e){
    if(!e->job_on){ snprintf(e->status,sizeof e->status,"nothing is running"); return; }
    e->job_stop_n++;
    ed_job_kill(e);
    snprintf(e->status,sizeof e->status,"stopping...");
}
static int ed_job_start(Editor *e,char *cmd,int kind){
    char cwd[1024];
    if(e->job_on){
        snprintf(e->status,sizeof e->status,"a command is still running (Ctrl+C in terminal or Shift+F5 stops it)");
        return 0;
    }
    cwd[0]=0;
    if(e->exdir[0]&&!GetFullPathNameA(e->exdir,sizeof cwd,cwd,NULL)) cwd[0]=0;
    e->job_kind=kind; e->job_lines=0; e->job_stop_n=0; e->job_partn=0;
    if(!ed_job_spawn(e,cmd,cwd)){
        ed_log(e,"%s: cannot start",kind?"run":"shell");
        snprintf(e->status,sizeof e->status,"%s: cannot start",kind?"run":"shell");
        return 0;
    }
    e->job_on=1; e->job_t0=GetTickCount();
    return 1;
}

static void ed_run_current(Editor *e){
    char exe[1024], cmd[2300];
    DWORD n;
    if(!e->path[0]){ snprintf(e->status,sizeof e->status,"no file open"); return; }
    if(e->is_binary){ snprintf(e->status,sizeof e->status,"cannot run a binary file"); return; }
    if(e->job_on){ snprintf(e->status,sizeof e->status,"already running (Shift+F5 stops it)"); return; }
    if(e->dirty&&!ed_save(e)) return;
    ed_diag_clear(e);
    n=GetModuleFileNameA(NULL,exe,sizeof exe);
    if(n==0||n>=sizeof exe){ snprintf(e->status,sizeof e->status,"cannot locate luc executable"); return; }
    e->log_expand=1; e->log_scroll=0; e->show_panel=1;
    ed_log(e,"$ luc %s",e->path);
#if defined(_WIN32)
    snprintf(cmd,sizeof cmd,"\"%s\" \"%s\"",exe,e->path);
#else
    { char qe[1100], qp[1100];
      if(!ed_git_quote(qe,sizeof qe,exe)||!ed_git_quote(qp,sizeof qp,e->path)){
          snprintf(e->status,sizeof e->status,"run: path is too long"); return; }
      snprintf(cmd,sizeof cmd,"exec %s %s",qe,qp); }
#endif
    if(ed_job_start(e,cmd,1))
        snprintf(e->status,sizeof e->status,"running %s  (Shift+F5 stops)",e->path);
    e->focus=0;
}

static void ed_cmd_run(Editor *e,const char *cmd){
    while(*cmd==' '||*cmd=='\t') cmd++;
    if(!strncmp(cmd,"goto",4)&&(cmd[4]==' '||cmd[4]=='\t')){ cmd+=4; while(*cmd==' '||*cmd=='\t') cmd++; }
    if(*cmd>='0'&&*cmd<='9'){ ed_goto_line(e,strtol(cmd,NULL,10)); return; }
    if(!strcmp(cmd,"reload")){
        if(!e->path[0]) snprintf(e->status,sizeof e->status,"no file open");
        else { ed_reload_disk(e); e->focus=0; snprintf(e->status,sizeof e->status,"reloaded from disk (Ctrl+Z undoes)"); }
        return;
    }
    if(!strcmp(cmd,"fold")){ ed_fold_toggle(e,e->cy); return; }
    if(!strcmp(cmd,"unfold")||!strcmp(cmd,"unfoldall")){ ed_fold_all(e,0); return; }
    if(!strcmp(cmd,"foldall")){ ed_fold_all(e,1); return; }
    if(!strncmp(cmd,"replace",7)&&(cmd[7]==0||cmd[7]==' '||cmd[7]=='\t')){
        const char *a=cmd+7,*sep; char query[256],repl[256]; size_t qn,rn;
        while(*a==' '||*a=='\t') a++;
        sep=strstr(a,"=>");
        if(!sep){ snprintf(e->status,sizeof e->status,"usage: :replace search text => replacement text"); return; }
        qn=(size_t)(sep-a); rn=strlen(sep+2);
        while(qn>0&&(a[qn-1]==' '||a[qn-1]=='\t')) qn--;
        sep+=2; while(*sep==' '||*sep=='\t') sep++; rn=strlen(sep);
        while(rn>0&&(sep[rn-1]==' '||sep[rn-1]=='\t')) rn--;
        if(!qn||qn>=sizeof query||rn>=sizeof repl){
            snprintf(e->status,sizeof e->status,"replace query must fit 255 bytes; replacement may be empty");
            return;
        }
        memcpy(query,a,qn); query[qn]=0;
        memcpy(repl,sep,rn); repl[rn]=0;
        ed_fnd_open(e,2,query);
        snprintf(e->fnd_repl,sizeof e->fnd_repl,"%s",repl);
        e->fnd_replace_valid=1;
        return;
    }
    if(!strncmp(cmd,"git",3)&&(cmd[3]==0||cmd[3]==' '||cmd[3]=='\t')){
        const char *a=cmd+3,*message=NULL; char action[32]="status";
        while(*a==' '||*a=='\t') a++;
        if(!*a){ ed_git_open(e); return; }   /* plain :git opens the Commit / Sync window */
        if(*a){
            size_t n=0;
            while(a[n]&&a[n]!=' '&&a[n]!='\t'&&n+1<sizeof action){ action[n]=a[n]; n++; }
            action[n]=0; a+=n; while(*a==' '||*a=='\t') a++;
            if(!strcmp(action,"commit")) message=a;
            else if(*a){ snprintf(e->status,sizeof e->status,"usage: :git [status|diff|stage|commit <message>]"); return; }
            if(strcmp(action,"status")&&strcmp(action,"diff")&&
               strcmp(action,"stage")&&strcmp(action,"commit")){
                snprintf(e->status,sizeof e->status,"usage: :git [status|diff|stage|commit <message>]"); return;
            }
        }
        ed_git_run(e,action,message);
        return;
    }
    if(!strcmp(cmd,"p")||!strcmp(cmd,"plugin")||!strcmp(cmd,"plugins")){
        ed_plug_scan(e);
        e->show_plugins=1; e->plug_sel=0;
        return;
    }
    if(!strcmp(cmd,"s")||!strcmp(cmd,"setting")||!strcmp(cmd,"settings")){
        ed_plug_scan(e);
        e->show_settings=1; e->set_tab=0; e->set_row=0; e->set_left=1;
        e->set_tab_top=0; e->set_row_top=0; e->set_edit=0; e->set_key_cap=0;
        return;
    }
    if(!strcmp(cmd,"keybind")||!strcmp(cmd,"keybinds")){
        ed_plug_scan(e);
        e->show_settings=1; e->set_tab=1; e->set_row=0; e->set_left=1;
        e->set_tab_top=0; e->set_row_top=0; e->set_edit=0; e->set_key_cap=0;
        return;
    }
    if(!strncmp(cmd,"findfile",8)&&(cmd[8]==0||cmd[8]==' '||cmd[8]=='\t')){
        const char *a=cmd+8;
        while(*a==' '||*a=='\t') a++;
        ed_fnd_open(e,1,a);
        return;
    }
    if(!strncmp(cmd,"filefind",8)&&(cmd[8]==0||cmd[8]==' '||cmd[8]=='\t')){
        const char *a=cmd+8;
        while(*a==' '||*a=='\t') a++;
        ed_fnd_open(e,1,a);
        return;
    }
    if(!strncmp(cmd,"ff",2)&&(cmd[2]==0||cmd[2]==' '||cmd[2]=='\t')){
        const char *a=cmd+2;
        while(*a==' '||*a=='\t') a++;
        ed_fnd_open(e,1,a);
        return;
    }
    if(!strncmp(cmd,"find",4)&&(cmd[4]==0||cmd[4]==' '||cmd[4]=='\t')){
        const char *a=cmd+4;
        while(*a==' '||*a=='\t') a++;
        if(*a){
            ed_find_all(e,a);
            snprintf(e->status,sizeof e->status,"%d found for '%s'",e->find_n,e->find_buf);
            ed_log(e,"%d found for '%s'",e->find_n,e->find_buf);
        } else ed_find_open(e);
        return;
    }
    if(!strncmp(cmd,"f",1)&&(cmd[1]==0||cmd[1]==' '||cmd[1]=='\t')){
        const char *a=cmd+1;
        while(*a==' '||*a=='\t') a++;
        if(*a){
            ed_find_all(e,a);
            snprintf(e->status,sizeof e->status,"%d found for '%s'",e->find_n,e->find_buf);
            ed_log(e,"%d found for '%s'",e->find_n,e->find_buf);
        } else ed_find_open(e);
        return;
    }
    if(!strcmp(cmd,"pf")||!strcmp(cmd,"pfind")||!strcmp(cmd,"psearch")){
        ed_pfind_open(e);
        return;
    }
    if(!strcmp(cmd,"run")){
        ed_run_current(e);
        return;
    }
    if(!strcmp(cmd,"help")||!strcmp(cmd,"?")){
        ed_log(e,":plugin - plugin list (Enter toggles)");
        ed_log(e,":setting - settings (Appearance, Keybinds, plugins)");
        ed_log(e,":keybind - keybind settings");
        ed_log(e,":theme [name] - editor colors (dark, light, plus plugin themes)");
        ed_log(e,":find [text] - find in the open file (Ctrl+F)");
        ed_log(e,":ff [text] - find files by name");
        ed_log(e,":pf / :pfind - search all project files (Ctrl+Shift+F)");
        ed_log(e,":replace old => new - preview and replace throughout project (F4 twice)");
        ed_log(e,":git - Git window (Commit tab, Sync tab with Pull/Push)");
        ed_log(e,":git [status|diff|stage|commit <message>] - Git actions printed here");
        ed_log(e,":run - run the current file (F5)");
        ed_log(e,"Ctrl+Tab / Ctrl+Shift+Tab - switch open file tabs");
        ed_log(e,"Ctrl+X/C/V - cut, copy, paste selected code");
        ed_log(e,"F6 - jump between live structural diagnostics");
        ed_log(e,"Ctrl+Up/Down - command history; Down restores your current input");
        ed_log(e,":<line> or :goto <line> - jump to a line (Ctrl+G)");
        ed_log(e,"Del / Ctrl+Del / Ctrl+Backspace - delete char / word forward / word back");
        ed_log(e,"Ctrl+Left/Right - jump by word; Home toggles first char / col 0; Ctrl+Home/End - file start/end");
        ed_log(e,"PgUp/PgDn - page; Ctrl+Up/Down (in code) - scroll the view");
        ed_log(e,"Tab / Shift+Tab on selected lines - indent / outdent");
        ed_log(e,"Ctrl+/ comment toggle; Ctrl+D duplicate line; Ctrl+Shift+K delete line; Alt+Up/Down move line; Ctrl+L select line");
        ed_log(e,"Fold: click the arrow left of a block, or Ctrl+Enter / F9 on its line; Shift+F9 or :unfold opens all; :foldall");
        ed_log(e,"Find bar (Ctrl+F): Alt+C match case, Alt+W whole word, Alt+R regex (. [] \\d \\w \\s * + ? ^ $ |)");
        ed_log(e,"Run: Shift+F5 or Ctrl+C in the terminal stops a running command");
        ed_log(e,":reload - load the file again from disk (lcode also reloads untouched files by itself)");
        ed_log(e,":help - this list");
        e->log_expand=1; e->log_scroll=0;
        return;
    }
    if(!strncmp(cmd,"theme",5)&&(cmd[5]==0||cmd[5]==' '||cmd[5]=='\t')){
        const char *a=cmd+5;
        char names[256];
        while(*a==' '||*a=='\t') a++;
        ed_theme_names(names,sizeof names);
        if(!*a){ ed_log(e,"theme: %s (%s)",ed_theme_cur,names); return; }
        if(ed_theme_apply(a)){ ed_cfg_save(e); ed_log(e,"theme: %s",ed_theme_cur); }
        else ed_log(e,"theme: unknown '%s' (%s)",a,names);
        return;
    }
    ed_log(e,"unknown command ':%s' (try :help)",cmd);
}
static void ed_shell_run(Editor *e){
    char line[1024], cmd[1280];
    size_t a=0, b;
    if(!e->shlen) return;
    memcpy(line,e->shbuf,e->shlen); line[e->shlen]=0;
    /* exit/quit leaves the editor (anything else runs as a shell command) */
    while(line[a]==' '||line[a]=='\t') a++;
    b=strlen(line);
    while(b>a&&(line[b-1]==' '||line[b-1]=='\t'||line[b-1]=='\r')) b--;
    line[b]=0;
    if(!strcmp(line+a,"exit")||!strcmp(line+a,"quit")||
       !strcmp(line+a,"EXIT")||!strcmp(line+a,"QUIT")){
        e->sh_quit=1; return;
    }
    ed_shell_hist_push(e,line);
    if(line[a]==':'){
        ed_cmd_run(e,line+a+1);
        e->shlen=0; e->shcur=0; e->shbuf[0]=0;
        e->shpos=e->shn; e->status[0]=0;
        return;
    }
    if(e->job_on){
        snprintf(e->status,sizeof e->status,"a command is still running (Ctrl+C stops it)");
        return;
    }
    ed_log(e,"$ %s",line);
    e->log_expand=1; e->log_scroll=0;   /* open the 3-row view for the output */
    ed_console_raw();   /* heal mode in case it was already clobbered */
    /* stdin is NUL: interactive programs get EOF instead of stealing keys */
#if defined(_WIN32)
    if(ed_shell_has_ps()) snprintf(cmd,sizeof cmd,"powershell -NoProfile -NonInteractive -Command %s",line);
    else snprintf(cmd,sizeof cmd,"cmd.exe /C %s",line);
#else
    (void)ed_shell_has_ps;
    snprintf(cmd,sizeof cmd,"%s",line);
#endif
    /* Runs in the open folder (relative paths like `luc core.luc` work), in the background */
    ed_job_start(e,cmd,0);
    e->shlen=0; e->shcur=0; e->status[0]=0;
}
/* Shell line keys; returns 1 when the key was consumed */
static int ed_shell_key(Editor *e,WORD vk,WCHAR ch,DWORD ctl){
    char hints[16][32];
    int ctrl=(ctl&(LEFT_CTRL_PRESSED|RIGHT_CTRL_PRESSED))!=0;
    int nh=ed_cmd_hint_list(e,hints,&e->cmdh_sel);
    if(e->job_on&&ctrl&&(ch==3||vk=='C')){ ed_job_stop(e); return 0; }
    if(ch==0&&ctrl&&(vk==VK_UP||vk==VK_DOWN)){
        ed_shell_hist_move(e,vk==VK_UP?-1:1);
        return 0;
    }
    if(ch==9&&nh>0){   /* Tab accepts the ':' command hint */
        if(e->cmdh_sel<0) e->cmdh_sel=0;
        if(e->cmdh_sel>=nh) e->cmdh_sel=nh-1;
        snprintf(e->shbuf,sizeof e->shbuf,":%s",hints[e->cmdh_sel]);
        e->shlen=strlen(e->shbuf); e->shcur=e->shlen;
        return 0;
    }
    if(ch==0&&(vk==VK_UP||vk==VK_DOWN)&&nh>0&&!e->log_expand){
        if(vk==VK_UP){ if(e->cmdh_sel>0) e->cmdh_sel--; }
        else { if(e->cmdh_sel+1<nh) e->cmdh_sel++; }
        return 0;
    }
    if(ch==27){   /* Esc: shrink log first, then leave the shell */
        if(e->log_expand){ e->log_expand=0; e->log_scroll=0; return 0; }
        e->focus=0; return 0;
    }
    if(ch==13){ ed_shell_run(e); return e->sh_quit; }
    if(ch==8){                            /* Backspace */
        if(e->shcur>0){
            e->shpos=e->shn;
            e->shcur--;
            memmove(&e->shbuf[e->shcur],&e->shbuf[e->shcur+1],e->shlen-e->shcur);
            if(e->shlen>0) e->shlen--;
            e->shbuf[e->shlen]=0;
        }
        return 0;
    }
    if(ed_bind_match(e,KB_COPY,vk,ctl)){   /* stops the shell cold: clear, collapse, leave */
        e->shlen=0; e->shcur=0; e->shbuf[0]=0;
        e->log_expand=0; e->log_scroll=0; e->focus=0;
        return 0;
    }
    if(ed_bind_match(e,KB_PASTE,vk,ctl)){   /* system clipboard first, code clipboard next */
        size_t slen=0; char *st=ed_sys_paste(&slen);
        const char *s=st?st:e->clip;
        size_t m=st?slen:e->cliplen, k=0;
        char clean[1024]; size_t cn=0;
        /* shell takes one line: cut at the first newline */
        while(k<m&&cn+1<sizeof clean){
            if(s[k]=='\n'||s[k]=='\r') break;
            clean[cn++]=s[k++];
        }
        if(st) free(st);
        if(cn==0) return 0;
        if(e->shlen+cn>=sizeof e->shbuf) cn=sizeof e->shbuf-e->shlen-1;
        if(cn==0) return 0;
        e->shpos=e->shn;
        memmove(&e->shbuf[e->shcur+cn],&e->shbuf[e->shcur],e->shlen-e->shcur+1);
        memcpy(&e->shbuf[e->shcur],clean,cn);
        e->shcur+=cn; e->shlen+=cn;
        return 0;
    }
    if(ch==0){
        if(vk==VK_LEFT&&e->shcur>0){ e->shcur--; return 0; }
        if(vk==VK_RIGHT&&e->shcur<e->shlen){ e->shcur++; return 0; }
        if(vk==VK_HOME){ e->shcur=0; return 0; }
        if(vk==VK_END){ e->shcur=e->shlen; return 0; }
        if(vk==VK_UP||vk==VK_DOWN){
            int show=e->log_expand?3:1;
            int max=e->logn-show; if(max<0) max=0;
            if(e->log_expand){   /* look up through the output */
                if(vk==VK_UP&&e->log_scroll<max) e->log_scroll++;
                if(vk==VK_DOWN&&e->log_scroll>0) e->log_scroll--;
                return 0;
            }
        }
        if(vk==VK_UP&&e->shn>0){
            ed_shell_hist_move(e,-1);
            return 0;
        }
        if(vk==VK_DOWN){
            ed_shell_hist_move(e,1);
            return 0;
        }
        if(ed_bind_match(e,KB_ICONS,vk,ctl)){ ed_icons_toggle(e); return 0; }
        return 0;
    }
    if(ch>=32){
        unsigned long cp;
        char tmp[4]; int m=0;
        if(e->shlen==0&&ch==':') e->cmdh_sel=0;
        if(ch>=0xD800&&ch<=0xDBFF){ e->surr_hi=ch; return 0; }
        if(ch>=0xDC00&&ch<=0xDFFF&&e->surr_hi){
            cp=0x10000UL+(((unsigned long)(e->surr_hi-0xD800))<<10)+(unsigned long)(ch-0xDC00);
            e->surr_hi=0;
        } else { e->surr_hi=0; cp=(unsigned long)ch; }
        if(cp<0x80) tmp[m++]=(char)cp;
        else if(cp<0x800){ tmp[m++]=(char)(0xC0|(cp>>6)); tmp[m++]=(char)(0x80|(cp&0x3F)); }
        else if(cp<0x10000){ tmp[m++]=(char)(0xE0|(cp>>12)); tmp[m++]=(char)(0x80|((cp>>6)&0x3F)); tmp[m++]=(char)(0x80|(cp&0x3F)); }
        else { tmp[m++]=(char)(0xF0|(cp>>18)); tmp[m++]=(char)(0x80|((cp>>12)&0x3F)); tmp[m++]=(char)(0x80|((cp>>6)&0x3F)); tmp[m++]=(char)(0x80|(cp&0x3F)); }
        if(e->shlen+(size_t)m>=sizeof e->shbuf) return 0;
        e->shpos=e->shn;
        memmove(&e->shbuf[e->shcur+m],&e->shbuf[e->shcur],e->shlen-e->shcur+1);
        memcpy(&e->shbuf[e->shcur],tmp,(size_t)m);
        e->shcur+=(size_t)m; e->shlen+=(size_t)m;
        return 0;
    }
    return 0;
}

/* Insert codepoint as UTF-8 */
static void ed_insert_cp(Editor *e,unsigned long cp){
    char tmp[4]; int m=0;
    if(cp<0x80) tmp[m++]=(char)cp;
    else if(cp<0x800){ tmp[m++]=(char)(0xC0|(cp>>6)); tmp[m++]=(char)(0x80|(cp&0x3F)); }
    else if(cp<0x10000){ tmp[m++]=(char)(0xE0|(cp>>12)); tmp[m++]=(char)(0x80|((cp>>6)&0x3F)); tmp[m++]=(char)(0x80|(cp&0x3F)); }
    else { tmp[m++]=(char)(0xF0|(cp>>18)); tmp[m++]=(char)(0x80|((cp>>12)&0x3F)); tmp[m++]=(char)(0x80|((cp>>6)&0x3F)); tmp[m++]=(char)(0x80|(cp&0x3F)); }
    ed_insert_bytes(e,tmp,(size_t)m);
}

