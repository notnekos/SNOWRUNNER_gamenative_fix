#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <wchar.h>
struct IUnknown;

// SnowRunner Steam build 26218478. Keep the system's DirectInput implementation.
using CreateDI = HRESULT(WINAPI *)(HINSTANCE,DWORD,REFIID,void **,IUnknown *);
static CreateDI directInput;
static INIT_ONCE init = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK loadInput(PINIT_ONCE, PVOID, PVOID*) {
    wchar_t path[MAX_PATH];
    UINT n=GetSystemDirectoryW(path,MAX_PATH);
    if (!n || n>=MAX_PATH-14) return FALSE;
    wcscpy_s(path+n,MAX_PATH-n,L"\\dinput8.dll");
    HMODULE systemInput=LoadLibraryW(path);
    if (!systemInput) return FALSE;
    directInput=reinterpret_cast<CreateDI>(GetProcAddress(systemInput,"DirectInput8Create"));
    return directInput!=nullptr;
}

static HANDLE output=INVALID_HANDLE_VALUE;
static HANDLE errStream=INVALID_HANDLE_VALUE;
static PVOID handler;
static ULONG_PTR base;
static DWORD start;
static volatile LONG busy, faults, throwsSeen, other;

struct Line {
    char data[1024];
    unsigned n=0;
    void put(char c) { if(n<sizeof(data)-2) data[n++]=c; }
    void add(const char *s) { while(*s) put(*s++); }
    void hex(ULONG_PTR x) {
        add("0x");
        int i=60;
        while(i && !(x>>i)) i-=4;
        for(;i>=0;i-=4) put("0123456789abcdef"[(x>>i)&15]);
    }
    void addr(ULONG_PTR x) {
        if(x-base<0x2e07000) {add("SnowRunner+");hex(x-base);}
        else hex(x);
    }
    void begin(const char *what) {
        add("[SRTrace] ");add(what);add(" ms=");hex(GetTickCount()-start);
        add(" tid=");hex(GetCurrentThreadId());
    }
    void send() {
        data[n++]='\n';
        data[n]='\0';
        DWORD wrote;
        if(output!=INVALID_HANDLE_VALUE) WriteFile(output,data,n,&wrote,nullptr);
        if(errStream && errStream!=INVALID_HANDLE_VALUE) WriteFile(errStream,data,n,&wrote,nullptr);
        OutputDebugStringA(data);
    }
};

#include "startup_heap_fix.inl"

struct CodeRange {
    ULONG_PTR rva;
    SIZE_T length;
};

static void recordCode(CodeRange range) {
    constexpr char digits[]="0123456789abcdef";
    for (SIZE_T offset=0; offset<range.length; offset+=32) {
        unsigned char bytes[32];
        const SIZE_T left=range.length-offset;
        const SIZE_T length=left<sizeof(bytes)?left:sizeof(bytes);
        const ULONG_PTR rva=range.rva+offset;
        const auto address=reinterpret_cast<const void*>(base+rva);
        if (!ReadProcessMemory(GetCurrentProcess(),address,bytes,length,nullptr)) break;
        Line line;
        line.begin("code");
        line.add(" rva=");
        line.hex(rva);
        line.add(" bytes=");
        for (SIZE_T i=0; i<length; ++i) {
            line.put(digits[bytes[i]>>4]);
            line.put(digits[bytes[i]&15]);
        }
        line.send();
    }
}

static void recordStartupFaultCode(ULONG_PTR pc) {
    const ULONG_PTR rva=pc-base;
    if (rva!=0x17bc81b && rva!=0x17714e4) return;
    static volatile LONG captured;
    if (InterlockedExchange(&captured,1)) return;
    // Code only. These are the two faulting functions and their common caller.
    constexpr CodeRange ranges[]={
        {0x17714a0,0x9e}, {0x17bc79d,0x101}, {0x18abd60,0x8c},
    };
    for (const auto range:ranges) recordCode(range);
}

// First-chance records can include exceptions the game subsequently handles.
// No changes to the context or the game's exception dispatch.
static LONG CALLBACK record(EXCEPTION_POINTERS *ex) {
    const auto r=ex->ExceptionRecord;
    DWORD code=r->ExceptionCode;
    if(code==EXCEPTION_STACK_OVERFLOW || code==0x406d1388 ||
       code==0x40010006 || code==0x4001000a || code==EXCEPTION_SINGLE_STEP)
        return EXCEPTION_CONTINUE_SEARCH;
    if(InterlockedCompareExchange(&busy,1,0)) return EXCEPTION_CONTINUE_SEARCH;
    DWORD saved=GetLastError();
    bool critical=(code>>28)==12 || code==EXCEPTION_BREAKPOINT || code==EXCEPTION_DATATYPE_MISALIGNMENT;
    LONG number=InterlockedIncrement(critical?&faults:code==0xe06d7363?&throwsSeen:&other);
    if(number<=(critical?256:64) || (number<65536 && !(number&(number-1)))) {
        Line line;
        line.begin("exception");
        line.add(" code=");line.hex(code);
        line.add(" pc=");line.addr(ex->ContextRecord->Rip);
        if((code==EXCEPTION_ACCESS_VIOLATION || code==EXCEPTION_IN_PAGE_ERROR) && r->NumberParameters>=2) {
            line.add(" access=");line.hex(r->ExceptionInformation[0]);
            line.add(" target=");line.hex(r->ExceptionInformation[1]);
        }
        line.send();
        void *frames[24];
        USHORT count=CaptureStackBackTrace(0,24,frames,nullptr);
        Line trace;
        trace.begin("frames");
        for(USHORT i=0;i<count;i++) {trace.put(' ');trace.addr((ULONG_PTR)frames[i]);}
        trace.send();
        if (code==EXCEPTION_ACCESS_VIOLATION) recordStartupFaultCode(ex->ContextRecord->Rip);
    }
    SetLastError(saved);
    InterlockedExchange(&busy,0);
    return EXCEPTION_CONTINUE_SEARCH;
}

static bool supported() {
    wchar_t name[MAX_PATH];
    DWORD n=GetModuleFileNameW(nullptr,name,MAX_PATH);
    if(!n || n>=MAX_PATH) return false;
    const wchar_t *leaf=wcsrchr(name,L'\\');
    if(!leaf || _wcsicmp(leaf+1,L"SnowRunner.exe")) return false;
    auto dos=(IMAGE_DOS_HEADER*)base;
    auto nt=(IMAGE_NT_HEADERS64*)(base+dos->e_lfanew);
    return nt->FileHeader.TimeDateStamp==0x6adb8627 && nt->OptionalHeader.SizeOfImage==0x2e07000 &&
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"wine_get_version");
}

static void attach() {
    start=GetTickCount();
    errStream=GetStdHandle(STD_ERROR_HANDLE);
    const wchar_t *locations[]={
#ifdef SR_TEST
        L"sr-selftest.log"
#else
        L"Z:\\storage\\emulated\\0\\Download\\SnowRunner-S25-trace.log",
        L"Z:\\storage\\emulated\\0\\Android\\data\\app.gamenative\\files\\SnowRunner-S25-trace.log",
        L"D:\\SnowRunner-S25-trace.log"
#endif
    };
    for(auto path:locations) {
        output=CreateFileW(path,FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,
                          OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(output!=INVALID_HANDLE_VALUE) break;
    }
    handler=AddVectoredExceptionHandler(1,record);
    Line line;
    line.begin(handler?"ready":"failed");
    line.add(" exe=");line.hex(base);
    line.add(" file=");line.hex(output!=INVALID_HANDLE_VALUE);
    line.send();
}

extern "C" __declspec(dllexport) HRESULT WINAPI DirectInput8Create(
    HINSTANCE inst,DWORD version,REFIID iid,void **out,IUnknown *outer) {
    if (handler) installStartupHeapFix();
    if(!InitOnceExecuteOnce(&init,loadInput,nullptr,nullptr) ||
       directInput==DirectInput8Create) return E_FAIL;
    return directInput(inst,version,iid,out,outer);
}

#ifndef SR_TEST
BOOL WINAPI DllMain(HINSTANCE,DWORD why,LPVOID) {
    if(why==DLL_PROCESS_ATTACH) {
        base=(ULONG_PTR)GetModuleHandleW(nullptr);
        if(supported()) {
            attach();
            installStartupHeapFix();
        }
    } else if(why==DLL_PROCESS_DETACH && handler) {
        RemoveVectoredExceptionHandler(handler);
        if(output!=INVALID_HANDLE_VALUE) CloseHandle(output);
    }
    return TRUE;
}
#else
int main() {
    base=(ULONG_PTR)GetModuleHandleW(nullptr);
    if(supported()) return 1;
    attach();
    if(!handler || output==INVALID_HANDLE_VALUE) return 2;
    __try { RaiseException(0xe0015253,0,0,nullptr); }
    __except(GetExceptionCode()==0xe0015253?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH) {}
    RemoveVectoredExceptionHandler(handler);
    CloseHandle(output);
    return other==1 && testStartupHeapFix() && InitOnceExecuteOnce(&init,loadInput,nullptr,nullptr) &&
           directInput!=DirectInput8Create ? 0 : 3;
}
#endif
