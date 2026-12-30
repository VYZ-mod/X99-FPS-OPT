// Read-only Large Pages / SeLockMemoryPrivilege diagnostic. Does not enable privileges.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <iostream>
#include <vector>
int wmain(){
 SIZE_T min=GetLargePageMinimum();
 HANDLE token=nullptr;
 if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token)){std::wcerr<<L"OpenProcessToken falhou: "<<GetLastError()<<L"\n";return 2;}
 DWORD bytes=0;GetTokenInformation(token,TokenPrivileges,nullptr,0,&bytes);
 std::vector<unsigned char>b(bytes);if(!bytes||!GetTokenInformation(token,TokenPrivileges,b.data(),bytes,&bytes)){CloseHandle(token);std::wcerr<<L"GetTokenInformation falhou.\n";return 3;}
 LUID luid{};if(!LookupPrivilegeValueW(nullptr,SE_LOCK_MEMORY_NAME,&luid)){CloseHandle(token);return 4;}
 auto*p=(TOKEN_PRIVILEGES*)b.data();bool found=false,enabled=false;
 for(DWORD i=0;i<p->PrivilegeCount;i++)if(p->Privileges[i].Luid.LowPart==luid.LowPart&&p->Privileges[i].Luid.HighPart==luid.HighPart){found=true;enabled=(p->Privileges[i].Attributes&SE_PRIVILEGE_ENABLED)!=0;}
 std::wcout<<L"GetLargePageMinimum: "<<min<<L" bytes\n";
 std::wcout<<L"SeLockMemoryPrivilege presente no token: "<<(found?L"sim":L"não")<<L"\n";
 std::wcout<<L"SeLockMemoryPrivilege habilitado no token: "<<(enabled?L"sim":L"não")<<L"\n";
 std::wcout<<L"Este diagnóstico não habilita privilégio nem aloca memória. Páginas grandes só serão usadas se o próprio aplicativo chamar VirtualAlloc com MEM_LARGE_PAGES e cumprir tamanho/alinhamento.\n";
 CloseHandle(token);return min?0:1;
}
