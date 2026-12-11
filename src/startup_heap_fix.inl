// Compatibility fix for SnowRunner Steam 26218478. The old string buffer is
// released by this one call before the string is overwritten. A bad old buffer
// must never be passed to the game's allocator.

//note from human: wtf is this shit lol

namespace {
constexpr ULONG_PTR releaseCallRva=0x18abd6c;
constexpr ULONG_PTR releaseFunctionRva=0x1771480;
constexpr ULONG_PTR chunkAlignment=16;
constexpr ULONG_PTR chunkHeaderSize=16;
constexpr ULONG_PTR maxUserAddress=0x7fffffffffff;
constexpr unsigned char releaseCallSignature[]={
    0x85,0xc9,0x75,0x08,0x49,0x8b,0x0e,0xe8,0x0f,0x57,0xec,0xff,
    0x8b,0x46,0x08,0x48,0xc7,0xc3,0xff,0xff,0xff,0xff,
};

struct ChunkHeader {
    ULONG_PTR previousSize;
    ULONG_PTR flags;
};

using ReleaseBuffer=void (*)(void *);
ReleaseBuffer releaseBuffer;
volatile LONG installing;
volatile LONG skippedBuffers;

template <typename Value>
bool readValue(ULONG_PTR address,Value &result) {
    if (address<0x10000 || address>maxUserAddress-sizeof(result)) return false;
    return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),
                             &result,sizeof(result),nullptr)!=FALSE;
}

bool validOldBuffer(void *buffer) {
    const auto address=reinterpret_cast<ULONG_PTR>(buffer);
    if (address<0x10000+chunkHeaderSize || address>maxUserAddress) return false;
    const ULONG_PTR chunk=address-chunkHeaderSize;

    ChunkHeader header{};
    if (!readValue(chunk,header) || !(header.flags&2)) return false;
    if ((chunk&(chunkAlignment-1)) && header.flags!=0xb) return false;
    const ULONG_PTR size=header.flags&~ULONG_PTR(3);
    if (size<8 || size>maxUserAddress-chunk-sizeof(ULONG_PTR)) return false;

    unsigned char nextFlags=0;
    if (!readValue(chunk+size+sizeof(ULONG_PTR),nextFlags) || !(nextFlags&1)) return false;

    if (!(header.flags&1) && !(header.previousSize&1)) {
        if (header.previousSize<8 || header.previousSize>chunk-0x10000) return false;
        ULONG_PTR previousFlags=0;
        if (!readValue(chunk-header.previousSize+sizeof(ULONG_PTR),previousFlags) ||
            (previousFlags&~ULONG_PTR(3))!=header.previousSize) return false;
    }
    return true;
}

void releaseOldStringBuffer(void *buffer) {
    if (!buffer) return;
    if (validOldBuffer(buffer)) {
        releaseBuffer(buffer);
        return;
    }
    const LONG count=InterlockedIncrement(&skippedBuffers);
    if (count<=8 || !(count&(count-1))) {
        Line line;
        line.begin("ignored invalid old string buffer");
        line.add(" count=");
        line.hex(count);
        line.send();
    }
}

unsigned char *reserveNear(ULONG_PTR site) {
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    const ULONG_PTR granularity=system.dwAllocationGranularity;
    ULONG_PTR address=(base+0x2e07000+granularity-1)&~(granularity-1);
    const ULONG_PTR limit=site+0x7fff0000;
    while (address<limit) {
        MEMORY_BASIC_INFORMATION memory{};
        if (!VirtualQuery(reinterpret_cast<void*>(address),&memory,sizeof(memory))) break;
        if (memory.State==MEM_FREE) {
            void *allocation=VirtualAlloc(reinterpret_cast<void*>(address),4096,
                                          MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
            if (allocation) return static_cast<unsigned char*>(allocation);
        }
        const ULONG_PTR end=reinterpret_cast<ULONG_PTR>(memory.BaseAddress)+memory.RegionSize;
        if (end<=address) break;
        address=(end+granularity-1)&~(granularity-1);
    }
    return nullptr;
}

void installStartupHeapFix() {
    if (InterlockedCompareExchange(&installing,1,0)) return;
    auto call=reinterpret_cast<unsigned char*>(base+releaseCallRva);
    if (memcmp(call-7,releaseCallSignature,sizeof(releaseCallSignature))) {
        // The on-disk instructions may be transformed by the normal Steam
        // loader. Retry after the game enters its DirectInput import.
        InterlockedExchange(&installing,0);
        return;
    }

    unsigned char *stub=reserveNear(reinterpret_cast<ULONG_PTR>(call));
    if (!stub) {
        InterlockedExchange(&installing,0);
        return;
    }
    // The branch island preserves the caller's stack and Win64 argument.
    unsigned char jump[]={0xff,0x25,0,0,0,0,0,0,0,0,0,0,0,0};
    const ULONG_PTR replacement=reinterpret_cast<ULONG_PTR>(&releaseOldStringBuffer);
    memcpy(jump+6,&replacement,sizeof(replacement));
    memcpy(stub,jump,sizeof(jump));
    DWORD oldStubProtection=0;
    DWORD oldCallProtection=0;
    if (!VirtualProtect(stub,sizeof(jump),PAGE_EXECUTE_READ,&oldStubProtection) ||
        !VirtualProtect(call,5,PAGE_EXECUTE_READWRITE,&oldCallProtection)) {
        VirtualFree(stub,0,MEM_RELEASE);
        InterlockedExchange(&installing,0);
        return;
    }
    FlushInstructionCache(GetCurrentProcess(),stub,sizeof(jump));
    releaseBuffer=reinterpret_cast<ReleaseBuffer>(base+releaseFunctionRva);
    const LONG displacement=static_cast<LONG>(reinterpret_cast<ULONG_PTR>(stub)-
                                              reinterpret_cast<ULONG_PTR>(call+5));
    memcpy(call+1,&displacement,sizeof(displacement));
    FlushInstructionCache(GetCurrentProcess(),call,5);
    DWORD ignored;
    VirtualProtect(call,5,oldCallProtection,&ignored);
    Line line;
    line.begin("startup heap fix active");
    line.send();
}

#ifdef SR_TEST
bool testStartupHeapFix() {
    alignas(16) ULONG_PTR chunk[8]={};
    chunk[1]=0x23;
    chunk[5]=1;
    void *buffer=&chunk[2];
    if (!validOldBuffer(buffer) ||
        validOldBuffer(reinterpret_cast<void*>(0x72656769745f6400ULL))) return false;
    chunk[5]=0;
    if (validOldBuffer(buffer)) return false;
    chunk[5]=1;
    chunk[1]=0x21;
    return !validOldBuffer(buffer);
}
#endif
}
