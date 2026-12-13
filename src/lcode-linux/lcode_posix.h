/* lcode_posix.h: the small slice of the Win32 API that LCode uses, built on
   POSIX + xterm escape codes. With it the same editor sources as lcode-window
   run in a Linux terminal: console input (keys + SGR mouse), window size,
   folders, files, child processes and the clipboard. */
#ifndef LCODE_POSIX_H
#define LCODE_POSIX_H
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

/* ---- basic types ---- */
typedef unsigned char BYTE;
typedef uint16_t WORD;
typedef uint32_t DWORD;
typedef int32_t LONG;
typedef int BOOL;
typedef int16_t SHORT;
typedef uint16_t WCHAR;
typedef unsigned long long ULONGLONG;
typedef void *HANDLE;
typedef void *HKEY;
typedef void *HGLOBAL;
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#define MAX_PATH 260
#define INFINITE 0xFFFFFFFFu
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define WAIT_OBJECT_0 0u
#define WAIT_TIMEOUT 258u
#define WAIT_FAILED 0xFFFFFFFFu
#define ERROR_SUCCESS 0
#define ERROR_FILE_NOT_FOUND 2
#define ERROR_ACCESS_DENIED 5
#define ERROR_NO_MORE_FILES 18
#define ERROR_ALREADY_EXISTS 183
#define STD_INPUT_HANDLE ((DWORD)-10)
#define STD_OUTPUT_HANDLE ((DWORD)-11)
#define STD_ERROR_HANDLE ((DWORD)-12)

/* ---- console ---- */
typedef struct { SHORT X, Y; } COORD;
typedef struct { SHORT Left, Top, Right, Bottom; } SMALL_RECT;
typedef struct {
    COORD dwSize, dwCursorPosition; WORD wAttributes;
    SMALL_RECT srWindow; COORD dwMaximumWindowSize;
} CONSOLE_SCREEN_BUFFER_INFO;
typedef struct {
    BOOL bKeyDown; WORD wRepeatCount, wVirtualKeyCode, wVirtualScanCode;
    union { WCHAR UnicodeChar; char AsciiChar; } uChar;
    DWORD dwControlKeyState;
} KEY_EVENT_RECORD;
typedef struct {
    COORD dwMousePosition; DWORD dwButtonState, dwControlKeyState, dwEventFlags;
} MOUSE_EVENT_RECORD;
typedef struct { COORD dwSize; } WINDOW_BUFFER_SIZE_RECORD;
typedef struct {
    WORD EventType;
    union { KEY_EVENT_RECORD KeyEvent; MOUSE_EVENT_RECORD MouseEvent;
            WINDOW_BUFFER_SIZE_RECORD WindowBufferSizeEvent; } Event;
} INPUT_RECORD;
#define KEY_EVENT 0x0001
#define MOUSE_EVENT 0x0002
#define WINDOW_BUFFER_SIZE_EVENT 0x0004
#define FOCUS_EVENT 0x0010
#define MOUSE_MOVED 0x0001
#define DOUBLE_CLICK 0x0002
#define MOUSE_WHEELED 0x0004
#define MOUSE_HWHEELED 0x0008
#define FROM_LEFT_1ST_BUTTON_PRESSED 0x0001
#define RIGHTMOST_BUTTON_PRESSED 0x0002
#define FROM_LEFT_2ND_BUTTON_PRESSED 0x0004
#define RIGHT_ALT_PRESSED 0x0001
#define LEFT_ALT_PRESSED 0x0002
#define RIGHT_CTRL_PRESSED 0x0004
#define LEFT_CTRL_PRESSED 0x0008
#define SHIFT_PRESSED 0x0010
#define ENABLE_PROCESSED_INPUT 0x0001
#define ENABLE_LINE_INPUT 0x0002
#define ENABLE_ECHO_INPUT 0x0004
#define ENABLE_WINDOW_INPUT 0x0008
#define ENABLE_MOUSE_INPUT 0x0010
#define ENABLE_INSERT_MODE 0x0020
#define ENABLE_QUICK_EDIT_MODE 0x0040
#define ENABLE_EXTENDED_FLAGS 0x0080
#define ENABLE_VIRTUAL_TERMINAL_INPUT 0x0200
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#define LF_FACESIZE 32
typedef struct {
    DWORD cbSize, nFont; COORD dwFontSize; unsigned FontFamily, FontWeight;
    WCHAR FaceName[LF_FACESIZE];
} CONSOLE_FONT_INFOEX;

#define VK_BACK 0x08
#define VK_TAB 0x09
#define VK_RETURN 0x0D
#define VK_SHIFT 0x10
#define VK_CONTROL 0x11
#define VK_MENU 0x12
#define VK_NUMPAD0 0x60
#define VK_NUMPAD9 0x69
#define VK_CAPITAL 0x14
#define VK_ESCAPE 0x1B
#define VK_LWIN 0x5B
#define VK_RWIN 0x5C
#define VK_NUMLOCK 0x90
#define VK_SCROLL 0x91
#define VK_LSHIFT 0xA0
#define VK_RSHIFT 0xA1
#define VK_LCONTROL 0xA2
#define VK_RCONTROL 0xA3
#define VK_LMENU 0xA4
#define VK_RMENU 0xA5
#define VK_SPACE 0x20
#define VK_PRIOR 0x21
#define VK_NEXT 0x22
#define VK_END 0x23
#define VK_HOME 0x24
#define VK_LEFT 0x25
#define VK_UP 0x26
#define VK_RIGHT 0x27
#define VK_DOWN 0x28
#define VK_INSERT 0x2D
#define VK_DELETE 0x2E
#define VK_F1 0x70
#define VK_F2 0x71
#define VK_F3 0x72
#define VK_F4 0x73
#define VK_F5 0x74
#define VK_F6 0x75
#define VK_F7 0x76
#define VK_F8 0x77
#define VK_F9 0x78
#define VK_F10 0x79
#define VK_F11 0x7A
#define VK_F12 0x7B
#define VK_F24 0x87
#define VK_OEM_1 0xBA
#define VK_OEM_PLUS 0xBB
#define VK_OEM_COMMA 0xBC
#define VK_OEM_MINUS 0xBD
#define VK_OEM_PERIOD 0xBE
#define VK_OEM_2 0xBF
#define VK_OEM_3 0xC0
#define VK_OEM_4 0xDB
#define VK_OEM_5 0xDC
#define VK_OEM_6 0xDD
#define VK_OEM_7 0xDE

/* ---- files ---- */
#define FILE_ATTRIBUTE_READONLY 0x01
#define FILE_ATTRIBUTE_HIDDEN 0x02
#define FILE_ATTRIBUTE_DIRECTORY 0x10
#define FILE_ATTRIBUTE_NORMAL 0x80
#define FILE_ATTRIBUTE_REPARSE_POINT 0x400
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#define MOVEFILE_REPLACE_EXISTING 0x1
#define MOVEFILE_WRITE_THROUGH 0x8
#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define FILE_SHARE_READ 1
#define FILE_SHARE_WRITE 2
#define OPEN_EXISTING 3
typedef struct { DWORD dwLowDateTime, dwHighDateTime; } FILETIME;
typedef struct {
    DWORD dwFileAttributes; FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime;
    DWORD nFileSizeHigh, nFileSizeLow, dwReserved0, dwReserved1;
    char cFileName[NAME_MAX+1]; char cAlternateFileName[14];
} WIN32_FIND_DATAA;

/* ---- processes ---- */
typedef struct { DWORD nLength; void *lpSecurityDescriptor; BOOL bInheritHandle; } SECURITY_ATTRIBUTES;
typedef struct {
    DWORD cb; DWORD dwFlags; WORD wShowWindow;
    HANDLE hStdInput, hStdOutput, hStdError;
} STARTUPINFOA;
typedef struct { HANDLE hProcess, hThread; DWORD dwProcessId, dwThreadId; } PROCESS_INFORMATION;
#define STARTF_USESHOWWINDOW 0x1
#define STARTF_USESTDHANDLES 0x100
#define SW_HIDE 0
#define CREATE_NO_WINDOW 0x08000000
#define HANDLE_FLAG_INHERIT 0x1

/* ---- registry (no registry here: every call fails) ---- */
#define HKEY_CURRENT_USER ((HKEY)(intptr_t)1)
#define HKEY_LOCAL_MACHINE ((HKEY)(intptr_t)2)
#define KEY_READ 0x20019
#define REG_SZ 1
static LONG RegOpenKeyExA(HKEY k,const char *s,DWORD o,DWORD sam,HKEY *out){ (void)k;(void)s;(void)o;(void)sam; if(out)*out=NULL; return ERROR_FILE_NOT_FOUND; }
static LONG RegEnumValueA(HKEY k,DWORD i,char *n,DWORD *nl,DWORD *r,DWORD *t,BYTE *d,DWORD *dl){ (void)k;(void)i;(void)n;(void)nl;(void)r;(void)t;(void)d;(void)dl; return ERROR_NO_MORE_FILES; }
static LONG RegCloseKey(HKEY k){ (void)k; return ERROR_SUCCESS; }
static BOOL GetCurrentConsoleFontEx(HANDLE h,BOOL m,CONSOLE_FONT_INFOEX *f){ (void)h;(void)m;(void)f; return FALSE; }
static BOOL SetCurrentConsoleFontEx(HANDLE h,BOOL m,CONSOLE_FONT_INFOEX *f){ (void)h;(void)m;(void)f; return FALSE; }

#define _stricmp strcasecmp
#define _strnicmp strncasecmp

/* ---- handles ---- */
enum { LCH_FD=1, LCH_PROC, LCH_FIND, LCH_CON_IN, LCH_CON_OUT };
typedef struct {
    int kind, fd;
    pid_t pid; int reaped, code;
    DIR *dir; char dirpath[PATH_MAX]; char pat[NAME_MAX+1];
} LcH;
static LcH lc_h_in={LCH_CON_IN,0,0,0,0,NULL,"",""};
static LcH lc_h_out={LCH_CON_OUT,1,0,0,0,NULL,"",""};
static LcH lc_h_err={LCH_CON_OUT,2,0,0,0,NULL,"",""};
static DWORD lc_last_error;
static DWORD GetLastError(void){ return lc_last_error; }
static void lc_set_err(void){
    lc_last_error = errno==EEXIST?ERROR_ALREADY_EXISTS : errno==ENOENT?ERROR_FILE_NOT_FOUND
                  : errno==EACCES||errno==EPERM?ERROR_ACCESS_DENIED : (DWORD)errno+1000;
}
static HANDLE lc_h_new(int kind){
    LcH *h=(LcH*)calloc(1,sizeof *h);
    if(h){ h->kind=kind; h->fd=-1; }
    return (HANDLE)h;
}
static HANDLE GetStdHandle(DWORD which){
    if(which==STD_INPUT_HANDLE) return (HANDLE)&lc_h_in;
    if(which==STD_OUTPUT_HANDLE) return (HANDLE)&lc_h_out;
    return (HANDLE)&lc_h_err;
}
static int lc_h_fd(HANDLE hv){
    LcH *h=(LcH*)hv;
    if(!h||hv==INVALID_HANDLE_VALUE) return -1;
    return h->fd;
}
static BOOL CloseHandle(HANDLE hv){
    LcH *h=(LcH*)hv;
    if(!h||hv==INVALID_HANDLE_VALUE) return FALSE;
    if(h==&lc_h_in||h==&lc_h_out||h==&lc_h_err) return TRUE;
    if(h->kind==LCH_FD&&h->fd>=0) close(h->fd);
    if(h->kind==LCH_PROC&&!h->reaped){ int st; if(waitpid(h->pid,&st,WNOHANG)==h->pid) h->reaped=1; }
    free(h);
    return TRUE;
}

/* ---- time / process info ---- */
static DWORD GetTickCount(void){
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts);
    return (DWORD)((unsigned long long)ts.tv_sec*1000ull+(unsigned long long)ts.tv_nsec/1000000ull);
}
static DWORD GetCurrentProcessId(void){ return (DWORD)getpid(); }

/* ---- environment: Windows names map to their XDG/HOME homes ---- */
static DWORD lc_env_put(const char *v,char *buf,DWORD cap){
    size_t n=strlen(v);
    if(!buf||cap<=n) return (DWORD)n+1;
    memcpy(buf,v,n+1); return (DWORD)n;
}
static DWORD GetEnvironmentVariableA(const char *name,char *buf,DWORD cap){
    const char *v; char tmp[PATH_MAX];
    if(!strcmp(name,"USERPROFILE")) name="HOME";
    if(!strcmp(name,"LOCALAPPDATA")||!strcmp(name,"APPDATA")){
        int local=name[0]=='L';
        v=getenv(local?"XDG_DATA_HOME":"XDG_CONFIG_HOME");
        if(v&&*v) return lc_env_put(v,buf,cap);
        v=getenv("HOME"); if(!v||!*v) return 0;
        snprintf(tmp,sizeof tmp,"%s/%s",v,local?".local/share":".config");
        { char mk[PATH_MAX]; size_t i;   /* make sure it exists, like on Windows */
          snprintf(mk,sizeof mk,"%s",tmp);
          for(i=1;mk[i];i++) if(mk[i]=='/'){ mk[i]=0; mkdir(mk,0755); mk[i]='/'; }
          mkdir(mk,0755); }
        return lc_env_put(tmp,buf,cap);
    }
    v=getenv(name);
    if(!v) return 0;
    return lc_env_put(v,buf,cap);
}
static BOOL SetEnvironmentVariableA(const char *name,const char *val){
    return (val?setenv(name,val,1):unsetenv(name))==0;
}

/* ---- paths and folders ---- */
static DWORD GetCurrentDirectoryA(DWORD cap,char *buf){
    char tmp[PATH_MAX];
    if(!getcwd(tmp,sizeof tmp)) return 0;
    return lc_env_put(tmp,buf,cap);
}
static BOOL SetCurrentDirectoryA(const char *p){ return chdir(p)==0; }
/* Absolute, '.'/'..' folded; works for paths that do not exist yet */
static DWORD GetFullPathNameA(const char *p,DWORD cap,char *out,char **filepart){
    char tmp[PATH_MAX*2], res[PATH_MAX*2]; size_t w=0; const char *s;
    if(filepart) *filepart=NULL;
    if(!p) return 0;
    if(p[0]=='/') snprintf(tmp,sizeof tmp,"%s",p);
    else { char cwd[PATH_MAX]; if(!getcwd(cwd,sizeof cwd)) return 0;
           snprintf(tmp,sizeof tmp,"%s/%s",cwd,p); }
    for(s=tmp;*s;){
        const char *e; size_t n;
        while(*s=='/'||*s=='\\') s++;
        if(!*s) break;
        for(e=s;*e&&*e!='/'&&*e!='\\';e++);
        n=(size_t)(e-s);
        if(n==1&&s[0]=='.'){}
        else if(n==2&&s[0]=='.'&&s[1]=='.'){ while(w>0&&res[w-1]!='/') w--; if(w>0) w--; }
        else { if(w+n+2>=sizeof res) return 0; res[w++]='/'; memcpy(res+w,s,n); w+=n; }
        s=e;
    }
    if(w==0) res[w++]='/';
    res[w]=0;
    if(w>=cap) return (DWORD)w+1;
    memcpy(out,res,w+1);
    if(filepart){ char *b=strrchr(out,'/'); *filepart=b?b+1:out; }
    return (DWORD)w;
}
static DWORD GetModuleFileNameA(void *mod,char *buf,DWORD cap){
    ssize_t n; (void)mod;
    if(!cap) return 0;
    n=readlink("/proc/self/exe",buf,cap-1);
    if(n<=0) return 0;
    if((DWORD)n>=cap-1){ buf[cap-1]=0; return cap; }
    buf[n]=0; return (DWORD)n;
}
/* PATH lookup for a program name ("powershell.exe" is never found here) */
static DWORD SearchPathA(const char *path,const char *file,const char *ext,DWORD cap,char *buf,char **fp){
    const char *P=path?path:getenv("PATH"); char dir[PATH_MAX], full[PATH_MAX*2];
    (void)ext; if(fp) *fp=NULL;
    if(!P||!file) return 0;
    while(*P){
        const char *c=strchr(P,':'); size_t n=c?(size_t)(c-P):strlen(P);
        if(n<sizeof dir){
            memcpy(dir,P,n); dir[n]=0;
            snprintf(full,sizeof full,"%s/%s",n?dir:".",file);
            if(access(full,X_OK)==0) return lc_env_put(full,buf,cap);
        }
        P+=n; if(*P==':') P++;
    }
    return 0;
}
static DWORD lc_attr_of(const char *path,const char *name){
    struct stat st, lst; DWORD a=0;
    if(lstat(path,&lst)!=0){ lc_set_err(); return INVALID_FILE_ATTRIBUTES; }
    if(S_ISLNK(lst.st_mode)){
        a|=FILE_ATTRIBUTE_REPARSE_POINT;
        if(stat(path,&st)!=0) st=lst;
    } else st=lst;
    if(S_ISDIR(st.st_mode)) a|=FILE_ATTRIBUTE_DIRECTORY;
    if(!(st.st_mode&0222)) a|=FILE_ATTRIBUTE_READONLY;
    if(name&&name[0]=='.'&&strcmp(name,".")&&strcmp(name,"..")) a|=FILE_ATTRIBUTE_HIDDEN;
    if(!a) a=FILE_ATTRIBUTE_NORMAL;
    return a;
}
static DWORD GetFileAttributesA(const char *p){
    const char *b=strrchr(p,'/');
    return lc_attr_of(p,b?b+1:p);
}
static BOOL SetFileAttributesA(const char *p,DWORD a){ (void)p;(void)a; return TRUE; }
static BOOL CreateDirectoryA(const char *p,void *sa){ (void)sa; if(mkdir(p,0777)==0) return TRUE; lc_set_err(); return FALSE; }
static BOOL RemoveDirectoryA(const char *p){ if(rmdir(p)==0) return TRUE; lc_set_err(); return FALSE; }
static BOOL DeleteFileA(const char *p){ if(unlink(p)==0) return TRUE; lc_set_err(); return FALSE; }
static BOOL MoveFileA(const char *a,const char *b){
    struct stat st;
    if(lstat(b,&st)==0){ errno=EEXIST; lc_set_err(); return FALSE; }   /* never overwrite */
    if(rename(a,b)==0) return TRUE; lc_set_err(); return FALSE;
}
static BOOL MoveFileExA(const char *a,const char *b,DWORD fl){
    (void)fl; if(rename(a,b)==0) return TRUE; lc_set_err(); return FALSE;
}
static BOOL CopyFileA(const char *a,const char *b,BOOL fail_if_exists){
    char buf[65536]; ssize_t n; int in, out, ok=1; struct stat st;
    in=open(a,O_RDONLY); if(in<0){ lc_set_err(); return FALSE; }
    if(fstat(in,&st)!=0) st.st_mode=0644;
    out=open(b,O_WRONLY|O_CREAT|O_TRUNC|(fail_if_exists?O_EXCL:0),st.st_mode&0777);
    if(out<0){ lc_set_err(); close(in); return FALSE; }
    while((n=read(in,buf,sizeof buf))>0)
        if(write(out,buf,(size_t)n)!=n){ ok=0; break; }
    if(n<0) ok=0;
    close(in); if(close(out)!=0) ok=0;
    return ok;
}
static HANDLE CreateFileA(const char *p,DWORD acc,DWORD share,SECURITY_ATTRIBUTES *sa,DWORD disp,DWORD fl,HANDLE tpl){
    int fd; HANDLE h; (void)share;(void)sa;(void)disp;(void)fl;(void)tpl;
    if(!strcmp(p,"NUL")) p="/dev/null";
    fd=open(p,(acc&GENERIC_WRITE)?((acc&GENERIC_READ)?O_RDWR:O_WRONLY):O_RDONLY);
    if(fd<0){ lc_set_err(); return INVALID_HANDLE_VALUE; }
    fcntl(fd,F_SETFD,FD_CLOEXEC);
    h=lc_h_new(LCH_FD); ((LcH*)h)->fd=fd;
    return h;
}

/* FindFirstFileA("dir/pattern"): readdir + fnmatch, "." and ".." included like Windows */
static BOOL FindNextFileA(HANDLE hv,WIN32_FIND_DATAA *fd){
    LcH *h=(LcH*)hv; struct dirent *de;
    if(!h||hv==INVALID_HANDLE_VALUE||h->kind!=LCH_FIND) return FALSE;
    while((de=readdir(h->dir))){
        char full[PATH_MAX*2]; struct stat st;
        if(fnmatch(h->pat,de->d_name,0)!=0) continue;
        memset(fd,0,sizeof *fd);
        snprintf(fd->cFileName,sizeof fd->cFileName,"%s",de->d_name);
        snprintf(full,sizeof full,"%s/%s",h->dirpath,de->d_name);
        fd->dwFileAttributes=lc_attr_of(full,de->d_name);
        if(fd->dwFileAttributes==INVALID_FILE_ATTRIBUTES) fd->dwFileAttributes=FILE_ATTRIBUTE_NORMAL;
        if(stat(full,&st)==0&&!S_ISDIR(st.st_mode)){
            unsigned long long sz=(unsigned long long)st.st_size;
            fd->nFileSizeLow=(DWORD)sz; fd->nFileSizeHigh=(DWORD)(sz>>32);
            { unsigned long long t=((unsigned long long)st.st_mtime+11644473600ull)*10000000ull;
              fd->ftLastWriteTime.dwLowDateTime=(DWORD)t; fd->ftLastWriteTime.dwHighDateTime=(DWORD)(t>>32); }
        }
        return TRUE;
    }
    lc_last_error=ERROR_NO_MORE_FILES;
    return FALSE;
}
static HANDLE FindFirstFileA(const char *pattern,WIN32_FIND_DATAA *fd){
    LcH *h; const char *sl=strrchr(pattern,'/'); const char *b2=strrchr(pattern,'\\');
    if(b2&&(!sl||b2>sl)) sl=b2;
    h=(LcH*)lc_h_new(LCH_FIND);
    if(!h) return INVALID_HANDLE_VALUE;
    if(sl){ size_t n=(size_t)(sl-pattern); if(n>=sizeof h->dirpath) n=sizeof h->dirpath-1;
            memcpy(h->dirpath,pattern,n); h->dirpath[n]=0; if(!n) strcpy(h->dirpath,"/");
            snprintf(h->pat,sizeof h->pat,"%s",sl+1); }
    else { strcpy(h->dirpath,"."); snprintf(h->pat,sizeof h->pat,"%s",pattern); }
    if(!h->pat[0]) strcpy(h->pat,"*");
    h->dir=opendir(h->dirpath);
    if(!h->dir){ lc_set_err(); free(h); return INVALID_HANDLE_VALUE; }
    if(!FindNextFileA((HANDLE)h,fd)){ closedir(h->dir); free(h); return INVALID_HANDLE_VALUE; }
    return (HANDLE)h;
}
static BOOL FindClose(HANDLE hv){
    LcH *h=(LcH*)hv;
    if(!h||hv==INVALID_HANDLE_VALUE) return FALSE;
    if(h->dir) closedir(h->dir);
    free(h); return TRUE;
}

/* ---- pipes and child processes (commands run through /bin/sh -c) ---- */
static BOOL CreatePipe(HANDLE *rd,HANDLE *wr,SECURITY_ATTRIBUTES *sa,DWORD sz){
    int p[2]; (void)sa;(void)sz;
    if(pipe(p)!=0){ lc_set_err(); return FALSE; }
    fcntl(p[0],F_SETFD,FD_CLOEXEC); fcntl(p[1],F_SETFD,FD_CLOEXEC);
    *rd=lc_h_new(LCH_FD); ((LcH*)*rd)->fd=p[0];
    *wr=lc_h_new(LCH_FD); ((LcH*)*wr)->fd=p[1];
    return TRUE;
}
static BOOL SetHandleInformation(HANDLE h,DWORD mask,DWORD flags){ (void)h;(void)mask;(void)flags; return TRUE; }
static BOOL ReadFile(HANDLE h,void *buf,DWORD n,DWORD *got,void *ov){
    ssize_t r; int fd=lc_h_fd(h); (void)ov;
    if(got) *got=0;
    if(fd<0) return FALSE;
    do r=read(fd,buf,n); while(r<0&&errno==EINTR);
    if(r<0){ lc_set_err(); return FALSE; }
    if(got) *got=(DWORD)r;
    return TRUE;
}
static void lc_tty_cooked(void);
static void lc_tty_raw(void);
static int lc_tty_is_raw;
static BOOL CreateProcessA(const char *app,char *cmd,void *pa,void *ta,BOOL inh,DWORD fl,
                           void *env,const char *cwd,STARTUPINFOA *si,PROCESS_INFORMATION *pi){
    pid_t pid; (void)app;(void)pa;(void)ta;(void)inh;(void)fl;(void)env;
    if(!cmd) return FALSE;
    pid=fork();
    if(pid<0){ lc_set_err(); return FALSE; }
    if(pid==0){
        if(si&&(si->dwFlags&STARTF_USESTDHANDLES)){
            int fi=lc_h_fd(si->hStdInput), fo=lc_h_fd(si->hStdOutput), fe=lc_h_fd(si->hStdError);
            if(fi==0||fi<0){ int nul=open("/dev/null",O_RDONLY); if(nul>=0){ dup2(nul,0); close(nul);} }
            else dup2(fi,0);
            if(fo>=0) dup2(fo,1);
            if(fe>=0) dup2(fe,2);
        }
        if(cwd&&*cwd&&chdir(cwd)!=0) _exit(127);
        execl("/bin/sh","sh","-c",cmd,(char*)NULL);
        _exit(127);
    }
    if(pi){
        LcH *h=(LcH*)lc_h_new(LCH_PROC);
        h->pid=pid;
        pi->hProcess=(HANDLE)h; pi->hThread=lc_h_new(LCH_FD);
        pi->dwProcessId=(DWORD)pid; pi->dwThreadId=0;
    }
    return TRUE;
}
static BOOL GetExitCodeProcess(HANDLE hv,DWORD *code){
    LcH *h=(LcH*)hv;
    if(!h||h->kind!=LCH_PROC) return FALSE;
    if(!h->reaped){
        int st; pid_t r=waitpid(h->pid,&st,WNOHANG);
        if(r==h->pid){ h->reaped=1; h->code=WIFEXITED(st)?WEXITSTATUS(st):128+WTERMSIG(st); }
        else { if(code) *code=259; return TRUE; }   /* STILL_ACTIVE */
    }
    if(code) *code=(DWORD)h->code;
    return TRUE;
}
/* popen/pclose with the exit code (not the raw wait status) */
#define _popen popen
static int _pclose(FILE *f){
    int st=pclose(f);
    if(st==-1) return -1;
    return WIFEXITED(st)?WEXITSTATUS(st):128+WTERMSIG(st);
}

/* ---- terminal: raw mode, xterm mouse, key/mouse decoding ---- */
static struct termios lc_tty_saved; static int lc_tty_have;
static volatile sig_atomic_t lc_winch;
static void lc_on_winch(int s){ (void)s; lc_winch=1; }
static void lc_out(const char *s){ ssize_t r=write(1,s,strlen(s)); (void)r; }
static void lc_tty_raw(void){
    struct termios t;
    if(!lc_tty_have){
        if(tcgetattr(0,&lc_tty_saved)!=0) return;
        lc_tty_have=1;
        { struct sigaction sa; memset(&sa,0,sizeof sa); sa.sa_handler=lc_on_winch; sigaction(SIGWINCH,&sa,NULL); }
        atexit(lc_tty_cooked);
    }
    t=lc_tty_saved;
    t.c_iflag&=~(tcflag_t)(BRKINT|ICRNL|INPCK|ISTRIP|IXON);
    t.c_oflag|=OPOST;
    t.c_cflag|=CS8;
    t.c_lflag&=~(tcflag_t)(ECHO|ICANON|IEXTEN|ISIG);
    t.c_cc[VMIN]=1; t.c_cc[VTIME]=0;
    tcsetattr(0,TCSANOW,&t);
    /* mouse: press/release + drag, SGR coords; modifyOtherKeys for Ctrl+Shift keys */
    fflush(stdout);
    lc_out("\x1b[?1000h\x1b[?1002h\x1b[?1006h\x1b[>4;1m");
    lc_tty_is_raw=1;
}
static void lc_tty_cooked(void){
    if(!lc_tty_have) return;
    fflush(stdout);
    if(lc_tty_is_raw) lc_out("\x1b[?1006l\x1b[?1002l\x1b[?1000l\x1b[>4;0m");
    tcsetattr(0,TCSANOW,&lc_tty_saved);
    lc_tty_is_raw=0;
}
static BOOL GetConsoleMode(HANDLE h,DWORD *m){
    LcH *c=(LcH*)h;
    if(!c||h==INVALID_HANDLE_VALUE||!isatty(c->fd)) return FALSE;
    if(m) *m=(c->kind==LCH_CON_IN)
        ? (lc_tty_is_raw?(ENABLE_MOUSE_INPUT|ENABLE_EXTENDED_FLAGS)
                        :(ENABLE_LINE_INPUT|ENABLE_ECHO_INPUT|ENABLE_PROCESSED_INPUT|ENABLE_EXTENDED_FLAGS))
        : ENABLE_VIRTUAL_TERMINAL_PROCESSING|1;
    return TRUE;
}
static BOOL SetConsoleMode(HANDLE h,DWORD m){
    LcH *c=(LcH*)h;
    if(!c||h==INVALID_HANDLE_VALUE) return FALSE;
    if(c->kind!=LCH_CON_IN) return TRUE;
    if(m&ENABLE_LINE_INPUT) lc_tty_cooked(); else lc_tty_raw();
    return TRUE;
}
static BOOL GetConsoleScreenBufferInfo(HANDLE h,CONSOLE_SCREEN_BUFFER_INFO *bi){
    struct winsize ws; int cols=80, rows=24; (void)h;
    if(ioctl(1,TIOCGWINSZ,&ws)==0&&ws.ws_col>0&&ws.ws_row>0){ cols=ws.ws_col; rows=ws.ws_row; }
    else if(!isatty(1)) return FALSE;
    memset(bi,0,sizeof *bi);
    bi->dwSize.X=(SHORT)cols; bi->dwSize.Y=(SHORT)rows;
    bi->srWindow.Left=0; bi->srWindow.Top=0;
    bi->srWindow.Right=(SHORT)(cols-1); bi->srWindow.Bottom=(SHORT)(rows-1);
    bi->dwMaximumWindowSize=bi->dwSize;
    return TRUE;
}

/* Decoded console events wait here until ReadConsoleInputW takes them */
#define LC_QMAX 256
static INPUT_RECORD lc_q[LC_QMAX]; static int lc_qh, lc_qn;
static unsigned char lc_ib[4096]; static size_t lc_in;
static DWORD lc_mbtn; static DWORD lc_lastclick_t; static int lc_lastclick_x=-1, lc_lastclick_y=-1; static DWORD lc_lastclick_b;
static void lc_push(const INPUT_RECORD *r){
    if(lc_qn>=LC_QMAX) return;
    lc_q[(lc_qh+lc_qn)%LC_QMAX]=*r; lc_qn++;
}
static void lc_key(WORD vk,unsigned ch,DWORD mods){
    INPUT_RECORD r;
    memset(&r,0,sizeof r);
    r.EventType=KEY_EVENT;
    r.Event.KeyEvent.bKeyDown=TRUE; r.Event.KeyEvent.wRepeatCount=1;
    r.Event.KeyEvent.wVirtualKeyCode=vk; r.Event.KeyEvent.dwControlKeyState=mods;
    if(ch>0xFFFF){   /* outside the BMP: UTF-16 surrogate pair, like Windows */
        unsigned c=ch-0x10000;
        r.Event.KeyEvent.uChar.UnicodeChar=(WCHAR)(0xD800+(c>>10)); lc_push(&r);
        r.Event.KeyEvent.uChar.UnicodeChar=(WCHAR)(0xDC00+(c&0x3FF)); lc_push(&r);
        return;
    }
    r.Event.KeyEvent.uChar.UnicodeChar=(WCHAR)ch;
    lc_push(&r);
}
static DWORD lc_mods(int m){   /* xterm modifier param: 1 + shift(1) alt(2) ctrl(4) */
    DWORD k=0; if(m<=1) return 0; m-=1;
    if(m&1) k|=SHIFT_PRESSED; if(m&2) k|=LEFT_ALT_PRESSED; if(m&4) k|=LEFT_CTRL_PRESSED;
    return k;
}
/* VK + character for a printable code point (US layout for punctuation) */
static void lc_char_key(unsigned c,DWORD mods){
    WORD vk=0;
    if(c>='a'&&c<='z') vk=(WORD)(c-32);
    else if(c>='A'&&c<='Z'){ vk=(WORD)c; mods|=SHIFT_PRESSED; }
    else if(c>='0'&&c<='9') vk=(WORD)c;
    else switch(c){
        case ' ': vk=VK_SPACE; break;
        case ';': case ':': vk=VK_OEM_1; break;   case '=': case '+': vk=VK_OEM_PLUS; break;
        case ',': case '<': vk=VK_OEM_COMMA; break; case '-': case '_': vk=VK_OEM_MINUS; break;
        case '.': case '>': vk=VK_OEM_PERIOD; break; case '/': case '?': vk=VK_OEM_2; break;
        case '`': case '~': vk=VK_OEM_3; break;   case '[': case '{': vk=VK_OEM_4; break;
        case '\\': case '|': vk=VK_OEM_5; break;  case ']': case '}': vk=VK_OEM_6; break;
        case '\'': case '"': vk=VK_OEM_7; break;
        case '!': vk='1'; break; case '@': vk='2'; break; case '#': vk='3'; break; case '$': vk='4'; break;
        case '%': vk='5'; break; case '^': vk='6'; break; case '&': vk='7'; break; case '*': vk='8'; break;
        case '(': vk='9'; break; case ')': vk='0'; break;
    }
    if(mods&LEFT_CTRL_PRESSED){   /* Ctrl+letter carries its control code, as on Windows */
        unsigned cc=c;
        if(c>='a'&&c<='z') cc=c-'a'+1; else if(c>='A'&&c<='Z') cc=c-'A'+1;
        else if(c==' '||c=='`'||c=='@') cc=0;
        lc_key(vk,cc,mods);
        return;
    }
    lc_key(vk,c,mods);
}
/* One terminal token at lc_ib[0]; returns bytes used, 0 = incomplete */
static size_t lc_parse(int final_try){
    unsigned char *b=lc_ib; size_t n=lc_in;
    unsigned c;
    if(!n) return 0;
    c=b[0];
    if(c==0x1b){
        if(n==1){ if(!final_try) return 0; lc_key(VK_ESCAPE,27,0); return 1; }
        if(b[1]=='['){
            size_t i=2; int prm[8]={0,0,0,0,0,0,0,0}, np=0, priv=0; unsigned fin;
            if(i<n&&(b[i]=='<'||b[i]=='>'||b[i]=='?')){ priv=b[i]; i++; }
            while(i<n&&((b[i]>='0'&&b[i]<='9')||b[i]==';'||b[i]==':')){
                if(b[i]==';'||b[i]==':'){ if(np<7) np++; }
                else prm[np]=prm[np]*10+(b[i]-'0');
                i++;
            }
            if(i>=n){ if(!final_try&&n<64) return 0; lc_key(VK_ESCAPE,27,0); return 1; }
            fin=b[i]; np++;
            if(priv=='<'&&(fin=='M'||fin=='m')){   /* SGR mouse */
                INPUT_RECORD r; int bt=prm[0], x=prm[1]-1, y=prm[2]-1; DWORD bit=0, now;
                memset(&r,0,sizeof r); r.EventType=MOUSE_EVENT;
                r.Event.MouseEvent.dwMousePosition.X=(SHORT)(x<0?0:x);
                r.Event.MouseEvent.dwMousePosition.Y=(SHORT)(y<0?0:y);
                if(bt&4) r.Event.MouseEvent.dwControlKeyState|=SHIFT_PRESSED;
                if(bt&8) r.Event.MouseEvent.dwControlKeyState|=LEFT_ALT_PRESSED;
                if(bt&16) r.Event.MouseEvent.dwControlKeyState|=LEFT_CTRL_PRESSED;
                if(bt&64){
                    int w=bt&3;
                    r.Event.MouseEvent.dwEventFlags=(w<2)?MOUSE_WHEELED:MOUSE_HWHEELED;
                    /* high word: +120 = up / right, -120 = down / left */
                    r.Event.MouseEvent.dwButtonState=((DWORD)(WORD)(SHORT)((w==0||w==3)?120:-120))<<16;
                    lc_push(&r); return i+1;
                }
                switch(bt&3){ case 0: bit=FROM_LEFT_1ST_BUTTON_PRESSED; break;
                              case 1: bit=FROM_LEFT_2ND_BUTTON_PRESSED; break;
                              case 2: bit=RIGHTMOST_BUTTON_PRESSED; break; }
                if(bt&32){ r.Event.MouseEvent.dwEventFlags=MOUSE_MOVED;
                           r.Event.MouseEvent.dwButtonState=lc_mbtn; lc_push(&r); return i+1; }
                if(fin=='M'){
                    lc_mbtn|=bit; now=GetTickCount();
                    if(bit==lc_lastclick_b&&x==lc_lastclick_x&&y==lc_lastclick_y&&now-lc_lastclick_t<500){
                        r.Event.MouseEvent.dwEventFlags=DOUBLE_CLICK; lc_lastclick_t=0;
                    } else { lc_lastclick_t=now; lc_lastclick_x=x; lc_lastclick_y=y; lc_lastclick_b=bit; }
                } else lc_mbtn&=~bit;
                r.Event.MouseEvent.dwButtonState=lc_mbtn;
                lc_push(&r); return i+1;
            }
            if(fin=='~'){
                DWORD m=lc_mods(np>1?prm[1]:1); int k=prm[0];
                if(k==27&&np>=3){ lc_char_key((unsigned)prm[2],lc_mods(prm[1])); return i+1; }  /* modifyOtherKeys */
                switch(k){
                    case 1: case 7: lc_key(VK_HOME,0,m); break;  case 4: case 8: lc_key(VK_END,0,m); break;
                    case 2: lc_key(VK_INSERT,0,m); break;          case 3: lc_key(VK_DELETE,0,m); break;
                    case 5: lc_key(VK_PRIOR,0,m); break;           case 6: lc_key(VK_NEXT,0,m); break;
                    case 11: case 12: case 13: case 14: case 15: lc_key((WORD)(VK_F1+k-11),0,m); break;
                    case 17: case 18: case 19: case 20: case 21: lc_key((WORD)(VK_F6+k-17),0,m); break;
                    case 23: case 24: lc_key((WORD)(VK_F11+k-23),0,m); break;
                    default: break;
                }
                return i+1;
            }
            if(fin=='u'){ lc_char_key((unsigned)prm[0],lc_mods(np>1?prm[1]:1)); return i+1; }  /* CSI u keys */
            { DWORD m=lc_mods(np>1?prm[1]:1);
              switch(fin){
                case 'A': lc_key(VK_UP,0,m); break;    case 'B': lc_key(VK_DOWN,0,m); break;
                case 'C': lc_key(VK_RIGHT,0,m); break; case 'D': lc_key(VK_LEFT,0,m); break;
                case 'H': lc_key(VK_HOME,0,m); break;  case 'F': lc_key(VK_END,0,m); break;
                case 'Z': lc_key(VK_TAB,9,SHIFT_PRESSED); break;
                case 'P': lc_key(VK_F1,0,m); break; case 'Q': lc_key(VK_F2,0,m); break;
                case 'R': lc_key(VK_F3,0,m); break; case 'S': lc_key(VK_F4,0,m); break;
                default: break;   /* focus reports, cursor reports...: dropped */
              } }
            return i+1;
        }
        if(b[1]=='O'){
            if(n<3){ if(!final_try) return 0; lc_key(VK_ESCAPE,27,0); return 1; }
            switch(b[2]){
                case 'A': lc_key(VK_UP,0,0); break;    case 'B': lc_key(VK_DOWN,0,0); break;
                case 'C': lc_key(VK_RIGHT,0,0); break; case 'D': lc_key(VK_LEFT,0,0); break;
                case 'H': lc_key(VK_HOME,0,0); break;  case 'F': lc_key(VK_END,0,0); break;
                case 'P': lc_key(VK_F1,0,0); break; case 'Q': lc_key(VK_F2,0,0); break;
                case 'R': lc_key(VK_F3,0,0); break; case 'S': lc_key(VK_F4,0,0); break;
                default: break;
            }
            return 3;
        }
        /* ESC + key = Alt + key */
        if(b[1]==0x7f){ lc_key(VK_BACK,8,LEFT_ALT_PRESSED); return 2; }
        if(b[1]>=0x20&&b[1]<0x7f){ lc_char_key(b[1],LEFT_ALT_PRESSED); return 2; }
        lc_key(VK_ESCAPE,27,0); return 1;
    }
    if(c==0x0d||c==0x0a){ lc_key(VK_RETURN,13,0); return 1; }
    if(c==0x09){ lc_key(VK_TAB,9,0); return 1; }
    if(c==0x7f){ lc_key(VK_BACK,8,0); return 1; }
    if(c==0x08){ lc_key(VK_BACK,0x7f,LEFT_CTRL_PRESSED); return 1; }   /* Ctrl+Backspace */
    if(c==0x00){ lc_key(VK_OEM_3,0,LEFT_CTRL_PRESSED); return 1; }     /* Ctrl+` / Ctrl+Space */
    if(c<0x1b){ lc_key((WORD)('A'+c-1),c,LEFT_CTRL_PRESSED); return 1; }
    if(c==0x1c){ lc_key(VK_OEM_5,0x1c,LEFT_CTRL_PRESSED); return 1; }
    if(c==0x1d){ lc_key(VK_OEM_6,0x1d,LEFT_CTRL_PRESSED); return 1; }
    if(c==0x1e){ lc_key('6',0x1e,LEFT_CTRL_PRESSED); return 1; }
    if(c==0x1f){ lc_key(VK_OEM_2,0x1f,LEFT_CTRL_PRESSED); return 1; }   /* Ctrl+/ (also Ctrl+_) */
    if(c<0x80){ lc_char_key(c,0); return 1; }
    {   /* UTF-8 */
        size_t len=(c>=0xF0)?4:(c>=0xE0)?3:(c>=0xC0)?2:1; unsigned cp; size_t k;
        if(len==1){ lc_char_key(0xFFFD,0); return 1; }
        if(n<len){ if(!final_try) return 0; lc_char_key(0xFFFD,0); return 1; }
        cp=c&(0x7F>>len);
        for(k=1;k<len;k++) cp=(cp<<6)|(b[k]&0x3F);
        lc_char_key(cp,0);
        return len;
    }
}
static void lc_drain(int final_try){
    size_t used;
    /* stop while the queue is nearly full: the rest waits in lc_ib (a big paste used to lose text) */
    while(lc_in&&lc_qn<LC_QMAX-8&&(used=lc_parse(final_try))>0){
        memmove(lc_ib,lc_ib+used,lc_in-used); lc_in-=used;
    }
}
/* Wait for console input (or a child process). Returns WAIT_OBJECT_0 / WAIT_TIMEOUT. */
static DWORD WaitForSingleObject(HANDLE hv,DWORD ms){
    LcH *h=(LcH*)hv;
    if(h&&h->kind==LCH_PROC){
        int st;
        if(h->reaped) return WAIT_OBJECT_0;
        if(ms==INFINITE){
            while(waitpid(h->pid,&st,0)<0) if(errno!=EINTR) return WAIT_FAILED;
        } else {
            DWORD t0=GetTickCount();
            for(;;){ pid_t r=waitpid(h->pid,&st,WNOHANG);
                     if(r==h->pid) break;
                     if(r<0) return WAIT_FAILED;
                     if(GetTickCount()-t0>=ms) return WAIT_TIMEOUT;
                     { struct timespec z={0,5000000}; nanosleep(&z,NULL); } }
        }
        h->reaped=1; h->code=WIFEXITED(st)?WEXITSTATUS(st):128+WTERMSIG(st);
        return WAIT_OBJECT_0;
    }
    if(!h||h->kind!=LCH_CON_IN) return WAIT_FAILED;
    {
        DWORD t0=GetTickCount();
        for(;;){
            fd_set rs; struct timeval tv, *tp=NULL; int rc; DWORD left=INFINITE;
            if(!lc_qn&&lc_in) lc_drain(lc_in==sizeof lc_ib);
            if(lc_qn) return WAIT_OBJECT_0;
            if(lc_winch){
                INPUT_RECORD r; CONSOLE_SCREEN_BUFFER_INFO bi;
                lc_winch=0; memset(&r,0,sizeof r); r.EventType=WINDOW_BUFFER_SIZE_EVENT;
                if(GetConsoleScreenBufferInfo(hv,&bi)) r.Event.WindowBufferSizeEvent.dwSize=bi.dwSize;
                lc_push(&r); return WAIT_OBJECT_0;
            }
            if(ms!=INFINITE){ DWORD el=GetTickCount()-t0; if(el>=ms) return WAIT_TIMEOUT; left=ms-el; }
            /* half-read escape sequence: give the rest 30 ms, then take it as typed */
            if(lc_in&&(left==INFINITE||left>30)) left=30;
            FD_ZERO(&rs); FD_SET(0,&rs);
            if(left!=INFINITE){ tv.tv_sec=left/1000; tv.tv_usec=(left%1000)*1000; tp=&tv; }
            rc=select(1,&rs,NULL,NULL,tp);
            if(rc<0){ if(errno==EINTR) continue; return WAIT_FAILED; }
            if(rc==0){ if(lc_in) lc_drain(1); continue; }
            { ssize_t r=read(0,lc_ib+lc_in,sizeof lc_ib-lc_in);
              if(r<=0) return WAIT_FAILED;
              lc_in+=(size_t)r; lc_drain(lc_in==sizeof lc_ib); }
        }
    }
}
static BOOL ReadConsoleInputW(HANDLE h,INPUT_RECORD *buf,DWORD n,DWORD *got){
    DWORD k=0;
    if(got) *got=0;
    if(!n) return TRUE;
    while(!lc_qn) if(WaitForSingleObject(h,INFINITE)!=WAIT_OBJECT_0) return FALSE;
    while(k<n&&lc_qn){ buf[k++]=lc_q[lc_qh]; lc_qh=(lc_qh+1)%LC_QMAX; lc_qn--; }
    if(got) *got=k;
    return TRUE;
}
static BOOL PeekConsoleInputW(HANDLE h,INPUT_RECORD *buf,DWORD n,DWORD *got){
    DWORD k=0; (void)h;
    if(lc_in) lc_drain(0);
    while(k<n&&k<(DWORD)lc_qn){ buf[k]=lc_q[(lc_qh+k)%LC_QMAX]; k++; }
    if(got) *got=k;
    return TRUE;
}
static BOOL GetNumberOfConsoleInputEvents(HANDLE h,DWORD *n){
    (void)h; if(lc_in) lc_drain(0); if(n) *n=(DWORD)lc_qn; return TRUE;
}

/* ---- clipboard: wl-copy / xclip / xsel, else OSC 52 (copy only) ---- */
static int lc_have(const char *prog){ char p[PATH_MAX]; return SearchPathA(NULL,prog,NULL,sizeof p,p,NULL)>0; }
static int lc_clip_copy(const char *s,size_t len){
    const char *cmd=NULL; FILE *f;
    if(getenv("WAYLAND_DISPLAY")&&lc_have("wl-copy")) cmd="wl-copy 2>/dev/null";
    else if(getenv("DISPLAY")&&lc_have("xclip")) cmd="xclip -selection clipboard -i 2>/dev/null";
    else if(getenv("DISPLAY")&&lc_have("xsel")) cmd="xsel -b -i 2>/dev/null";
    if(cmd&&(f=popen(cmd,"w"))){
        int ok=fwrite(s,1,len,f)==len;
        if(pclose(f)==0&&ok) return 1;
    }
    {   /* OSC 52: most terminals (also over SSH) put this on the clipboard */
        static const char T[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        size_t i, o=0; char *b=(char*)malloc(len/3*4+8);
        if(!b) return 0;
        for(i=0;i+2<len;i+=3){ unsigned v=((unsigned char)s[i]<<16)|((unsigned char)s[i+1]<<8)|(unsigned char)s[i+2];
            b[o++]=T[v>>18]; b[o++]=T[(v>>12)&63]; b[o++]=T[(v>>6)&63]; b[o++]=T[v&63]; }
        if(i<len){ unsigned v=(unsigned char)s[i]<<16; if(i+1<len) v|=(unsigned char)s[i+1]<<8;
            b[o++]=T[v>>18]; b[o++]=T[(v>>12)&63]; b[o++]=(i+1<len)?T[(v>>6)&63]:'='; b[o++]='='; }
        b[o]=0;
        fflush(stdout); lc_out("\x1b]52;c;"); lc_out(b); lc_out("\x07");
        free(b);
    }
    return 1;
}
static char *lc_clip_paste(size_t *outlen){
    const char *cmd=NULL; FILE *f; char *s=NULL; size_t n=0, cap=0, r;
    *outlen=0;
    if(getenv("WAYLAND_DISPLAY")&&lc_have("wl-paste")) cmd="wl-paste -n 2>/dev/null";
    else if(getenv("DISPLAY")&&lc_have("xclip")) cmd="xclip -selection clipboard -o 2>/dev/null";
    else if(getenv("DISPLAY")&&lc_have("xsel")) cmd="xsel -b -o 2>/dev/null";
    if(!cmd||!(f=popen(cmd,"r"))) return NULL;
    for(;;){
        if(n+4096>cap){ char *t=(char*)realloc(s,cap=cap?cap*2:8192); if(!t){ free(s); pclose(f); return NULL; } s=t; }
        r=fread(s+n,1,cap-n-1,f); if(!r) break; n+=r;
    }
    pclose(f);
    if(!n){ free(s); return NULL; }
    s[n]=0; *outlen=n;
    return s;
}
#endif
