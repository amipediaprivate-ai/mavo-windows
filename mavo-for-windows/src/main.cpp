#include <windows.h>
#include <commctrl.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#pragma comment(linker,"\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace fs = std::filesystem;
constexpr UINT Results = WM_APP + 1;
constexpr size_t Limit = 100000;
struct Entry { std::wstring name, type, size, modified; bool directory; };
struct Batch { unsigned generation; std::vector<Entry> entries; bool done = false; DWORD error = 0; bool limited = false; };
HWND window, list, pathBox, status, sources, details, choose, up, refresh, leftTitle, rightTitle, brand, section, subtitle;
HWND projectTab, toolsTab, searchPlaceholder, category, imageCategory, audioCategory, videoCategory;
HWND workspaceTitle, workspaceHint, sourceHint, emptyIcon, emptyTitle, emptyHint, emptyChoose, detailIcon, detailHint;
HWND brandIcon;
HFONT font, bold;
HBRUSH whiteBrush, backgroundBrush;
std::vector<Entry> entries;
std::vector<std::wstring> roots;
std::wstring current;
std::atomic<unsigned> generation{0};
std::jthread worker;
bool loading = false;
void layout();
int scale = 96;
int px(int n) { return MulDiv(n, scale, 96); }
std::wstring errorText(DWORD code) {
 wchar_t* text = nullptr;
 FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0, reinterpret_cast<wchar_t*>(&text), 0, nullptr);
 std::wstring result = text ? text : L"未知读取错误";
 if (text) LocalFree(text);
 return result;
}
std::wstring readableSize(ULONGLONG value) {
 if (value < 1024) return std::to_wstring(value) + L" B";
 const wchar_t* units[] = {L"KB", L"MB", L"GB", L"TB", L"PB"};
 double size = static_cast<double>(value); int unit = -1;
 do { size /= 1024; ++unit; } while (size >= 1024 && unit < 4);
 wchar_t text[64]; swprintf_s(text, L"%.1f %s", size, units[unit]); return text;
}
std::wstring dateText(FILETIME utc) {
 FILETIME local; SYSTEMTIME time{};
 if (!FileTimeToLocalFileTime(&utc, &local) || !FileTimeToSystemTime(&local, &time)) return L"—";
 wchar_t text[64]; swprintf_s(text, L"%04u/%02u/%02u %02u:%02u", time.wYear,time.wMonth,time.wDay,time.wHour,time.wMinute); return text;
}
std::wstring nativePath(const std::wstring& value) {
 if (value.starts_with(L"\\\\?\\")) return value;
 if (value.starts_with(L"\\\\")) return L"\\\\?\\UNC\\" + value.substr(2);
 return L"\\\\?\\" + value;
}
void setStatus(const std::wstring& value) { SetWindowTextW(status, value.c_str()); }
void stopWorker() {
 if (!worker.joinable()) return;
 worker.request_stop();
 // A worker may be delivering a batch through SendMessage. Pump those sends
 // while waiting so switching folders cannot deadlock the UI thread.
 while (WaitForSingleObject(worker.native_handle(), 0) == WAIT_TIMEOUT) {
  MSG message;
  PeekMessageW(&message, nullptr, Results, Results, PM_NOREMOVE);
  Sleep(1);
 }
 worker.join();
}
void navigate(const std::wstring& target) {
 const std::wstring destination = target;
 const unsigned token = ++generation;
 stopWorker();
 current = destination; entries.clear(); loading = true;
 ShowWindow(emptyIcon,SW_HIDE); ShowWindow(emptyTitle,SW_HIDE); ShowWindow(emptyHint,SW_HIDE); ShowWindow(emptyChoose,SW_HIDE);
 ShowWindow(sourceHint,SW_HIDE); ShowWindow(sources,SW_SHOW); EnableWindow(refresh,TRUE);
 ShowWindow(detailIcon,SW_HIDE); ShowWindow(detailHint,SW_HIDE);
 ShowWindow(details,SW_SHOW); ShowWindow(list,SW_SHOW);
 SetWindowTextW(workspaceTitle,fs::path(current).filename().empty() ? current.c_str() : fs::path(current).filename().c_str());
 SetWindowTextW(workspaceHint,L"当前目录 · 按文件系统顺序显示");
 ListView_SetItemCountEx(list, 0, 0);
 SetWindowTextW(pathBox, current.c_str());
 SetWindowTextW(details, L"文件详情\r\n\r\n选择一个文件或文件夹\r\n查看基本信息。");
 setStatus(L"正在读取 · 已加载 0 项");
 EnableWindow(up, fs::path(current).parent_path() != fs::path(current));
 worker = std::jthread([target = destination, token](std::stop_token stop) {
  auto batch = std::make_unique<Batch>(); batch->generation = token;
  auto send = [&]() {
   // One outstanding batch bounds the producer queue and applies backpressure.
   SendMessageW(window, Results, 0, reinterpret_cast<LPARAM>(batch.get()));
   batch = std::make_unique<Batch>(); batch->generation = token;
  };
  WIN32_FIND_DATAW data{};
  auto pattern = nativePath(target); if (!pattern.ends_with(L"\\")) pattern += L"\\"; pattern += L"*";
  HANDLE find = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
  if (find == INVALID_HANDLE_VALUE) {
   batch->error = GetLastError();
   if (batch->error == ERROR_FILE_NOT_FOUND) {
    DWORD attrs = GetFileAttributesW(nativePath(target).c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) batch->error = 0;
   }
   batch->done = true; if (!stop.stop_requested()) send(); return;
  }
  size_t count = 0;
  for (;;) {
   if (stop.stop_requested()) break;
   std::wstring name = data.cFileName;
   if (name != L"." && name != L"..") {
    if (count == Limit) { batch->limited = true; break; }
    bool directory = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    auto extension = fs::path(name).extension().wstring();
    std::wstring type = directory ? L"文件夹" : extension.empty() ? L"文件" : extension.substr(1) + L" 文件";
    if (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) type += std::wstring(L"（链接/占位）");
    batch->entries.push_back({std::move(name),type,directory ? L"—" : readableSize((static_cast<ULONGLONG>(data.nFileSizeHigh) << 32) | data.nFileSizeLow),dateText(data.ftLastWriteTime),directory});
    ++count;
    if (batch->entries.size() == 256) send();
   }
   if (!FindNextFileW(find, &data)) { auto error = GetLastError(); if (error != ERROR_NO_MORE_FILES) batch->error = error; break; }
  }
  FindClose(find);
  batch->done = true; if (!stop.stop_requested()) send();
 });
}
void pickFolder() {
 IFileOpenDialog* dialog = nullptr;
 if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) { setStatus(L"无法打开文件夹选择窗口"); return; }
 DWORD options; dialog->GetOptions(&options); dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
 dialog->SetTitle(L"选择要浏览的文件夹");
 if (SUCCEEDED(dialog->Show(window))) {
  IShellItem* item = nullptr;
  if (SUCCEEDED(dialog->GetResult(&item))) {
   PWSTR value = nullptr;
   if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &value))) {
    std::wstring path(value); CoTaskMemFree(value);
    auto existing = std::find(roots.begin(),roots.end(),path);
    int index;
    if (existing == roots.end()) { roots.push_back(path); index = static_cast<int>(roots.size()-1); SendMessageW(sources, LB_ADDSTRING,0,reinterpret_cast<LPARAM>(path.c_str())); }
    else index = static_cast<int>(existing-roots.begin());
    SendMessageW(sources,LB_SETCURSEL,index,0); navigate(path);
   }
   item->Release();
  }
 }
 dialog->Release();
}
HWND control(const wchar_t* cls, const wchar_t* text, DWORD style, int id) {
 HWND result = CreateWindowExW(0,cls,text,WS_CHILD | WS_VISIBLE | style,0,0,0,0,window,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
 SendMessageW(result,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE); return result;
}
void layout() {
 RECT r; GetClientRect(window,&r); int w=r.right,h=r.bottom;
 int left=px(248),right=px(334),top=px(114),bottom=px(30),gap=px(16);
 auto move=[](HWND control,int x,int y,int width,int height){MoveWindow(control,x,y,std::max(1,width),std::max(1,height),TRUE);};
 move(brand,px(68),px(8),px(140),px(30));
 move(brandIcon,px(18),px(14),px(36),px(36));
 move(subtitle,px(68),px(38),px(172),px(20));
 move(section,left+gap,px(12),px(64),px(40));
 move(projectTab,left+px(88),px(12),px(64),px(40));
 move(toolsTab,left+px(160),px(12),px(64),px(40));
 move(searchPlaceholder,left+px(270),px(18),std::max(px(160),w-left-px(500)),px(28));
 move(choose,w-px(160),px(74),px(144),px(30));
 move(category,gap,px(74),px(76),px(30));
 move(imageCategory,px(100),px(74),px(76),px(30));
 move(audioCategory,px(184),px(74),px(76),px(30));
 move(videoCategory,px(268),px(74),px(76),px(30));
 move(refresh,w-px(242),px(74),px(72),px(30));
 move(up,left+gap,top+px(60),px(80),px(28));
 move(pathBox,left+px(108),top+px(64),w-left-right-px(128),px(24));
 move(leftTitle,gap,top+gap,left-gap*2,px(28));
 move(sourceHint,gap,top+px(64),left-gap*2,px(70));
 move(sources,gap,top+px(52),left-gap*2,h-top-bottom-px(64));
 move(workspaceTitle,left+gap,top+px(14),px(180),px(26));
 move(workspaceHint,left+px(200),top+px(18),w-left-right-px(220),px(24));
 move(list,left+1,top+px(102),w-left-right-2,h-top-bottom-px(103));
 int center=left+(w-left-right)/2, middle=top+(h-top-bottom)/2;
 move(emptyIcon,center-px(40),middle-px(115),px(80),px(64));
 move(emptyTitle,center-px(190),middle-px(27),px(380),px(32));
 move(emptyHint,center-px(220),middle+px(16),px(440),px(52));
 move(emptyChoose,center-px(80),middle+px(88),px(160),px(38));
 move(rightTitle,w-right+gap,top+gap,right-gap*2,px(30));
 move(details,w-right+gap,top+px(58),right-gap*2,h-top-bottom-px(68));
 move(detailIcon,w-right+(right-px(64))/2,top+px(105),px(64),px(60));
 move(detailHint,w-right+gap,top+px(190),right-gap*2,px(100));
 move(status,gap,h-bottom+px(5),w-gap*2,px(22)); InvalidateRect(window,nullptr,TRUE);
}
LRESULT CALLBACK procedure(HWND hwnd,UINT message,WPARAM wp,LPARAM lp) {
 switch(message) {
 case WM_CREATE: {
  window=hwnd;
  font=CreateFontW(-px(14),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Microsoft YaHei UI");
  bold=CreateFontW(-px(22),0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
  brand=control(L"STATIC",L"Mavo",SS_LEFT,0); SendMessageW(brand,WM_SETFONT,reinterpret_cast<WPARAM>(bold),TRUE);
  brandIcon=control(L"STATIC",L"",SS_OWNERDRAW,303);
  section=control(L"BUTTON",L"资产",BS_OWNERDRAW,201);
  projectTab=control(L"BUTTON",L"项目",BS_OWNERDRAW,202); EnableWindow(projectTab,FALSE);
  toolsTab=control(L"BUTTON",L"工具",BS_OWNERDRAW,203); EnableWindow(toolsTab,FALSE);
  subtitle=control(L"STATIC",L"管理每一项数字资产",SS_LEFT,0);
  searchPlaceholder=control(L"EDIT",L"搜索功能将在后续版本开放",ES_READONLY | ES_AUTOHSCROLL,0); EnableWindow(searchPlaceholder,FALSE);
  category=control(L"BUTTON",L"全部文件",BS_OWNERDRAW,204);
  imageCategory=control(L"BUTTON",L"图片",BS_OWNERDRAW,205); EnableWindow(imageCategory,FALSE);
  audioCategory=control(L"BUTTON",L"音频",BS_OWNERDRAW,206); EnableWindow(audioCategory,FALSE);
  videoCategory=control(L"BUTTON",L"视频",BS_OWNERDRAW,207); EnableWindow(videoCategory,FALSE);
  choose=control(L"BUTTON",L"＋ 选择文件夹",BS_OWNERDRAW,101);
  up=control(L"BUTTON",L"↑ 上一级",BS_OWNERDRAW,102);
  refresh=control(L"BUTTON",L"刷新",BS_OWNERDRAW,103); EnableWindow(refresh,FALSE);
  EnableWindow(up,FALSE); pathBox=control(L"EDIT",L"添加文件夹后，在这里浏览目录",ES_READONLY | ES_AUTOHSCROLL,0);
  leftTitle=control(L"STATIC",L"文件来源",SS_LEFT,0); rightTitle=control(L"STATIC",L"基本信息",SS_LEFT,0);
  sources=control(L"LISTBOX",L"",LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_VSCROLL | WS_HSCROLL,104);
  SendMessageW(sources,LB_SETHORIZONTALEXTENT,px(900),0);
  sourceHint=control(L"STATIC",L"尚未添加文件夹\r\n\r\n通过右上角按钮选择本地目录",SS_LEFT,0);
  ShowWindow(sources,SW_HIDE);
  workspaceTitle=control(L"STATIC",L"全部文件",SS_LEFT,0);
  workspaceHint=control(L"STATIC",L"本地目录浏览",SS_RIGHT,0);
  emptyIcon=control(L"STATIC",L"",SS_OWNERDRAW,301);
  emptyTitle=control(L"STATIC",L"从一个文件夹开始",SS_CENTER,0); SendMessageW(emptyTitle,WM_SETFONT,reinterpret_cast<WPARAM>(bold),TRUE);
  emptyHint=control(L"STATIC",L"选择本地文件夹，查看其中的文件与子目录。\r\n文件保留在原位置，Mavo 仅读取基本信息。",SS_CENTER,0);
  emptyChoose=control(L"BUTTON",L"＋ 选择文件夹",BS_OWNERDRAW,101);
  detailIcon=control(L"STATIC",L"",SS_OWNERDRAW,302);
  detailHint=control(L"STATIC",L"尚未选择文件\r\n\r\n选择文件后，这里将显示\r\n名称、路径、大小及修改时间。",SS_CENTER,0);
  details=control(L"EDIT",L"选择文件夹后浏览内容。\r\n\r\n这里只读取文件基本信息。",ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,0);
  list=control(WC_LISTVIEWW,L"",LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS,105);
  ShowWindow(list,SW_HIDE);ShowWindow(details,SW_HIDE);
  ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
  const wchar_t* columns[]={L"名称",L"类型",L"大小",L"修改时间"}; int widths[]={270,150,100,170};
  for(int i=0;i<4;++i){LVCOLUMNW column{};column.mask=LVCF_TEXT | LVCF_WIDTH;column.pszText=const_cast<wchar_t*>(columns[i]);column.cx=px(widths[i]);ListView_InsertColumn(list,i,&column);}
  status=control(L"STATIC",L"请选择一个文件夹，开始浏览 · 仅显示当前目录",SS_LEFT,0);
  return 0;
 }
 case Results: {
  auto& batch=*reinterpret_cast<Batch*>(lp);
  if(batch.generation!=generation.load()) return 0;
  for(auto& entry:batch.entries) entries.push_back(std::move(entry));
  ListView_SetItemCountEx(list,static_cast<int>(entries.size()),LVSICF_NOSCROLL);
  loading=!batch.done;
  auto text=std::wstring(loading ? L"正在读取 · 已加载 " : L"读取完成 · ")+std::to_wstring(entries.size())+L" 项";
  if(batch.error) text=L"读取未完成 · 已加载 "+std::to_wstring(entries.size())+L" 项 · "+errorText(batch.error);
  else if(batch.limited) text=L"已达到 100,000 项上限 · 当前列表不完整";
  else if(batch.done && entries.empty()) text=L"此文件夹为空 · 0 个项目";
  setStatus(text); return 0;
 }
 case WM_COMMAND:
  if(LOWORD(wp)==101) pickFolder();
  if(LOWORD(wp)==102 && !current.empty()) navigate(fs::path(current).parent_path().wstring());
  if(LOWORD(wp)==103 && !current.empty()) navigate(current);
  if(LOWORD(wp)==104 && HIWORD(wp)==LBN_SELCHANGE){auto index=SendMessageW(sources,LB_GETCURSEL,0,0);if(index>=0 && static_cast<size_t>(index)<roots.size()) navigate(roots[index]);}
  return 0;
 case WM_NOTIFY: {
  auto header=reinterpret_cast<NMHDR*>(lp); if(header->hwndFrom!=list) break;
  if(header->code==LVN_GETDISPINFOW){auto info=reinterpret_cast<NMLVDISPINFOW*>(lp);int index=info->item.iItem;if(index>=0 && static_cast<size_t>(index)<entries.size() && (info->item.mask & LVIF_TEXT)) {auto& e=entries[index]; const std::wstring* fields[]={&e.name,&e.type,&e.size,&e.modified};if(info->item.iSubItem>=0 && info->item.iSubItem<4) info->item.pszText=const_cast<wchar_t*>(fields[info->item.iSubItem]->c_str());}return 0;}
  if(header->code==LVN_ITEMCHANGED){int index=ListView_GetNextItem(list,-1,LVNI_SELECTED);if(index>=0 && static_cast<size_t>(index)<entries.size()){auto&e=entries[index];auto text=e.name+L"\r\n\r\n类型\r\n"+e.type+L"\r\n\r\n大小\r\n"+e.size+L"\r\n\r\n修改时间\r\n"+e.modified+L"\r\n\r\n完整路径\r\n"+(fs::path(current)/e.name).wstring();SetWindowTextW(details,text.c_str());}return 0;}
  if(header->code==NM_DBLCLK){auto action=reinterpret_cast<NMITEMACTIVATE*>(lp);int index=action->iItem;if(index>=0 && static_cast<size_t>(index)<entries.size() && entries[index].directory) navigate((fs::path(current)/entries[index].name).wstring());return 0;}
  break;
 }
 case WM_SIZE: layout();return 0;
 case WM_GETMINMAXINFO: {auto info=reinterpret_cast<MINMAXINFO*>(lp);info->ptMinTrackSize={px(1100),px(640)};return 0;}
 case WM_DRAWITEM: {
  auto draw=reinterpret_cast<DRAWITEMSTRUCT*>(lp);HDC dc=draw->hDC;RECT r=draw->rcItem;
  if(draw->CtlID==303) {
   HBRUSH brush=CreateSolidBrush(RGB(63,100,232));auto oldBrush=SelectObject(dc,brush);auto oldPen=SelectObject(dc,GetStockObject(NULL_PEN));
   RoundRect(dc,0,0,r.right,r.bottom,px(10),px(10));SelectObject(dc,oldBrush);SelectObject(dc,oldPen);DeleteObject(brush);
   SetBkMode(dc,TRANSPARENT);SetTextColor(dc,RGB(255,255,255));auto oldFont=SelectObject(dc,bold);DrawTextW(dc,L"M",1,&r,DT_CENTER | DT_VCENTER | DT_SINGLELINE);SelectObject(dc,oldFont);return TRUE;
  }
  if(draw->CtlType==ODT_BUTTON) {
   bool primary=draw->CtlID==101, active=draw->CtlID==201 || draw->CtlID==204;
   bool disabled=(draw->itemState & ODS_DISABLED)!=0, pressed=(draw->itemState & ODS_SELECTED)!=0;
   COLORREF fill=primary ? (pressed ? RGB(52,86,212) : RGB(63,100,232)) : active ? RGB(238,242,255) : RGB(255,255,255);
   HBRUSH brush=CreateSolidBrush(fill);HPEN pen=CreatePen(PS_SOLID,1,primary || active ? fill : RGB(231,234,240));
   auto oldBrush=SelectObject(dc,brush);auto oldPen=SelectObject(dc,pen);
   RoundRect(dc,r.left,r.top,r.right,r.bottom,px(8),px(8));
   SelectObject(dc,oldBrush);SelectObject(dc,oldPen);DeleteObject(brush);DeleteObject(pen);
   SetBkMode(dc,TRANSPARENT);SetTextColor(dc,disabled ? RGB(152,161,178) : primary ? RGB(255,255,255) : active ? RGB(63,100,232) : RGB(75,86,104));
   auto oldFont=SelectObject(dc,font);wchar_t text[128];GetWindowTextW(draw->hwndItem,text,128);DrawTextW(dc,text,-1,&r,DT_SINGLELINE | DT_CENTER | DT_VCENTER);
   if(draw->itemState & ODS_FOCUS){InflateRect(&r,-px(3),-px(3));DrawFocusRect(dc,&r);}SelectObject(dc,oldFont);return TRUE;
  }
  if(draw->CtlID==301 || draw->CtlID==302) {
   FillRect(dc,&r,whiteBrush);HPEN pen=CreatePen(PS_SOLID,px(2),RGB(152,169,211));HBRUSH brush=CreateSolidBrush(RGB(238,242,255));
   auto oldPen=SelectObject(dc,pen);auto oldBrush=SelectObject(dc,brush);
   if(draw->CtlID==301){RoundRect(dc,px(6),px(16),r.right-px(6),r.bottom-px(6),px(6),px(6));MoveToEx(dc,px(8),px(17),nullptr);LineTo(dc,px(8),px(8));LineTo(dc,px(32),px(8));LineTo(dc,px(40),px(17));}
   else {RoundRect(dc,px(14),px(5),r.right-px(14),r.bottom-px(5),px(5),px(5));MoveToEx(dc,px(22),px(24),nullptr);LineTo(dc,r.right-px(22),px(24));MoveToEx(dc,px(22),px(34),nullptr);LineTo(dc,r.right-px(22),px(34));}
   SelectObject(dc,oldPen);SelectObject(dc,oldBrush);DeleteObject(pen);DeleteObject(brush);return TRUE;
  }
  break;
 }
 case WM_CTLCOLORSTATIC: case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX:
  SetTextColor(reinterpret_cast<HDC>(wp),(reinterpret_cast<HWND>(lp)==subtitle || reinterpret_cast<HWND>(lp)==sourceHint || reinterpret_cast<HWND>(lp)==emptyHint || reinterpret_cast<HWND>(lp)==detailHint || reinterpret_cast<HWND>(lp)==workspaceHint) ? RGB(105,115,134) : RGB(32,41,57));SetBkColor(reinterpret_cast<HDC>(wp),RGB(255,255,255));return reinterpret_cast<LRESULT>(whiteBrush);
 case WM_PAINT: {PAINTSTRUCT ps;HDC dc=BeginPaint(hwnd,&ps);RECT r;GetClientRect(hwnd,&r);FillRect(dc,&r,whiteBrush);HPEN pen=CreatePen(PS_SOLID,1,RGB(231,234,240));auto old=SelectObject(dc,pen);int top=px(114),bottom=r.bottom-px(30);MoveToEx(dc,0,px(64),nullptr);LineTo(dc,r.right,px(64));MoveToEx(dc,0,top,nullptr);LineTo(dc,r.right,top);MoveToEx(dc,px(248),top,nullptr);LineTo(dc,px(248),bottom);MoveToEx(dc,r.right-px(334),top,nullptr);LineTo(dc,r.right-px(334),bottom);MoveToEx(dc,0,bottom,nullptr);LineTo(dc,r.right,bottom);SelectObject(dc,old);DeleteObject(pen);EndPaint(hwnd,&ps);return 0;}
 case WM_CLOSE:
  ++generation;
  stopWorker();
  DestroyWindow(hwnd);return 0;
 case WM_DESTROY:PostQuitMessage(0);return 0;
 }
 return DefWindowProcW(hwnd,message,wp,lp);
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int show) {
 SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);scale=GetDpiForSystem();
 CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_LISTVIEW_CLASSES};InitCommonControlsEx(&controls);
 whiteBrush=CreateSolidBrush(RGB(255,255,255));backgroundBrush=CreateSolidBrush(RGB(245,247,251));
 WNDCLASSW cls{};cls.lpfnWndProc=procedure;cls.hInstance=instance;cls.lpszClassName=L"MavoNativeBrowser";cls.hCursor=LoadCursor(nullptr,IDC_ARROW);cls.hbrBackground=whiteBrush;RegisterClassW(&cls);
 HWND main=CreateWindowExW(0,cls.lpszClassName,L"Mavo",WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,px(1440),px(900),nullptr,nullptr,instance,nullptr);
 ShowWindow(main,show);UpdateWindow(main);MSG message;while(GetMessageW(&message,nullptr,0,0)>0){TranslateMessage(&message);DispatchMessageW(&message);}
 DeleteObject(font);DeleteObject(bold);DeleteObject(whiteBrush);DeleteObject(backgroundBrush);CoUninitialize();return 0;
}
