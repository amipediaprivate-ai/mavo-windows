#define wWinMain unusedApplicationEntry
#include "../src/main.cpp"
#include <fstream>
#include <iostream>

bool waitForRead() {
 auto deadline = GetTickCount64() + 10000;
 while (loading && GetTickCount64() < deadline) {
  MSG message;
  while (PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) {
   TranslateMessage(&message); DispatchMessageW(&message);
  }
  Sleep(1);
 }
 return !loading;
}
int main(int argc, char**) {
 wchar_t executable[32768];GetModuleFileNameW(nullptr,executable,32768);
 auto buildDirectory=fs::path(executable).parent_path().parent_path();
 auto fixture = buildDirectory / (L"browser-fixture-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
 fs::create_directories(fixture / L"空文件夹");
 for (int i=0;i<1030;++i) std::ofstream(fixture / (L"测试文件-" + std::to_wstring(i) + L".txt")) << "mavo";
 CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
 INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_LISTVIEW_CLASSES};InitCommonControlsEx(&controls);
 whiteBrush=CreateSolidBrush(RGB(255,255,255));
 WNDCLASSW cls{};cls.lpfnWndProc=procedure;cls.hInstance=GetModuleHandleW(nullptr);cls.lpszClassName=L"MavoTestWindow";RegisterClassW(&cls);
 HWND test=CreateWindowW(cls.lpszClassName,L"Test",WS_OVERLAPPEDWINDOW,0,0,1200,800,nullptr,nullptr,cls.hInstance,nullptr);
 if(argc>1) {
  ShowWindow(test,SW_SHOWNOACTIVATE);UpdateWindow(test);
  RECT rect;GetClientRect(test,&rect);HDC screen=GetDC(test), memory=CreateCompatibleDC(screen);
  BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);info.bmiHeader.biWidth=rect.right;info.bmiHeader.biHeight=-rect.bottom;info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;info.bmiHeader.biCompression=BI_RGB;
  void* pixels=nullptr;HBITMAP bitmap=CreateDIBSection(screen,&info,DIB_RGB_COLORS,&pixels,nullptr,0);auto old=SelectObject(memory,bitmap);
  PrintWindow(test,memory,PW_CLIENTONLY);
  BITMAPFILEHEADER file{};file.bfType=0x4D42;file.bfOffBits=sizeof(file)+sizeof(BITMAPINFOHEADER);file.bfSize=file.bfOffBits+rect.right*rect.bottom*4;
  std::ofstream output(buildDirectory / "homepage.bmp",std::ios::binary);output.write(reinterpret_cast<char*>(&file),sizeof(file));output.write(reinterpret_cast<char*>(&info.bmiHeader),sizeof(BITMAPINFOHEADER));output.write(static_cast<char*>(pixels),rect.right*rect.bottom*4);output.close();
  SelectObject(memory,old);DeleteObject(bitmap);DeleteDC(memory);ReleaseDC(test,screen);
 }
 int failures=0;
 auto check=[&](bool condition,const char* name){std::cout << (condition ? "PASS " : "FAIL ") << name << '\n';if(!condition)++failures;};
 check(GetWindowLongW(emptyTitle,GWL_STYLE)&WS_VISIBLE,"homepage has first-run guidance");
 check(!(GetWindowLongW(list,GWL_STYLE)&WS_VISIBLE),"homepage hides empty table before folder selection");
 check(!IsWindowEnabled(searchPlaceholder) && !IsWindowEnabled(projectTab),"unimplemented homepage features are disabled");
 navigate(fixture.wstring());
 check(waitForRead() && entries.size()==1031,"real directory enumeration across multiple batches");
 check(ListView_GetItemCount(list)==1031,"virtual list receives all entries");
 auto found=std::find_if(entries.begin(),entries.end(),[](const Entry& entry){return entry.name==L"空文件夹" && entry.directory;});
 check(found!=entries.end(),"Unicode names and directory classification");
 navigate(fixture.wstring());
 Sleep(20); // Let the worker reach its synchronous batch delivery.
 navigate((fixture / L"空文件夹").wstring());
 check(waitForRead() && entries.empty(),"switch during scan rejects stale batches without deadlock");
 navigate((fixture / L"不存在").wstring());
 check(waitForRead() && entries.empty(),"missing directory completes without crashing");
 wchar_t text[512];GetWindowTextW(status,text,512);
 check(std::wstring(text).find(L"读取未完成")!=std::wstring::npos,"missing directory exposes failure state");
 check(readableSize(5ULL*1024*1024*1024)==L"5.0 GB","64 bit file size formatting");
 navigate(fixture.wstring());Sleep(20);
 SendMessageW(test,WM_CLOSE,0,0);
 check(!IsWindow(test),"closing during batch delivery stops worker");
 DeleteObject(font);DeleteObject(bold);DeleteObject(whiteBrush);CoUninitialize();
 // Keep the isolated fixture under the build tree for inspection.
 return failures ? 1 : 0;
}
