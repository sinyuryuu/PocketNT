// Generic child HWND composition, shapes, paint clipping, and alpha.
#include <windows.h>
#include <d3d11.h>
#include <dcomp.h>
#include <cstdio>
#include <cstdlib>
static HINSTANCE instance;
static const COLORREF red=RGB(220,0,0), blue=RGB(0,0,220), green=RGB(0,220,0);
static const COLORREF clear=CLR_INVALID;
static LRESULT CALLBACK paint(HWND w, UINT m, WPARAM a, LPARAM b) {
  if(m==WM_ERASEBKGND) return 1;
  if(m!=WM_PAINT) return DefWindowProcW(w,m,a,b);
  PAINTSTRUCT p{}; RECT r{};
  HDC dc=BeginPaint(w,&p);
  COLORREF colour=(COLORREF)GetWindowLongPtrW(w,GWLP_USERDATA);
  if(colour!=clear) { GetClientRect(w,&r); HBRUSH br=CreateSolidBrush(colour); FillRect(dc,&r,br); DeleteObject(br); }
  EndPaint(w,&p); return 0;
}
static HWND make(DWORD ex,DWORD style,HWND parent,int x,int y,int w,int h,COLORREF colour) {
  HWND hwnd=CreateWindowExW(ex,L"RegionCompositionProbe",nullptr,style,x,y,w,h,parent,nullptr,instance,nullptr);
  if(hwnd) SetWindowLongPtrW(hwnd,GWLP_USERDATA,colour);
  return hwnd;
}
static bool ring(HWND w) {
  HRGN all=CreateRectRgn(0,0,200,120), hole=CreateRectRgn(50,30,150,90);
  if(!all || !hole || CombineRgn(all,all,hole,RGN_DIFF)==ERROR) return false;
  DeleteObject(hole);
  if(!SetWindowRgn(w,all,TRUE)) { DeleteObject(all); return false; }
  return true;
}
static void pump(unsigned ms=350) {
  DWORD start=GetTickCount();
  do { MSG m; while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&m); Sleep(5); } while(GetTickCount()-start<ms);
}
static HRESULT attach(ID3D11Device* dev,ID3D11DeviceContext* dc,IDCompositionDevice* comp,HWND w,IDCompositionTarget** target) {
  IDCompositionVisual* v=nullptr; IDCompositionSurface* s=nullptr; ID3D11Texture2D* tex=nullptr; ID3D11RenderTargetView* view=nullptr;
  POINT at{};
  HRESULT hr=comp->CreateTargetForHwnd(w,TRUE,target);
  if(SUCCEEDED(hr)) hr=comp->CreateVisual(&v);
  if(SUCCEEDED(hr)) hr=comp->CreateSurface(200,120,DXGI_FORMAT_B8G8R8A8_UNORM,DXGI_ALPHA_MODE_PREMULTIPLIED,&s);
  if(SUCCEEDED(hr)) hr=s->BeginDraw(nullptr,__uuidof(ID3D11Texture2D),(void**)&tex,&at);
  if(SUCCEEDED(hr)) hr=dev->CreateRenderTargetView(tex,nullptr,&view);
  if(SUCCEEDED(hr)) { float rgb[]={0,220.f/255,0,1}; dc->ClearRenderTargetView(view,rgb); hr=s->EndDraw(); }
  if(SUCCEEDED(hr)) hr=v->SetContent(s);
  if(SUCCEEDED(hr)) hr=(*target)->SetRoot(v);
  if(SUCCEEDED(hr)) hr=comp->Commit();
  if(SUCCEEDED(hr)) hr=comp->WaitForCommitCompletion();
  if(view) view->Release(); if(tex) tex->Release(); if(s) s->Release(); if(v) v->Release();
  return hr;
}
static bool near_color(COLORREF a,COLORREF b) {
  return a!=CLR_INVALID && abs(int(GetRValue(a))-GetRValue(b))<=2 && abs(int(GetGValue(a))-GetGValue(b))<=2 && abs(int(GetBValue(a))-GetBValue(b))<=2;
}
static bool sample(const char* label,HWND parent,COLORREF base,COLORREF rim,COLORREF hole) {
  HDC screen=GetDC(nullptr);
  POINT pts[]={{10,10},{40,40},{120,80}}; COLORREF actual[3]{};
  for(int i=0;i<3;++i){ ClientToScreen(parent,&pts[i]); actual[i]=GetPixel(screen,pts[i].x,pts[i].y); }
  ReleaseDC(nullptr,screen);
  bool ok=near_color(actual[0],base)&&near_color(actual[1],rim)&&near_color(actual[2],hole);
  // Stable success output: the pixel comparison already allows a two-unit rounding tolerance.
  printf("%s: pixels %s\n",label,ok?"PASS":"FAIL");
  if(!ok) printf("  base %06lx rim %06lx hole %06lx\n",actual[0],actual[1],actual[2]);
  fflush(stdout);
  return ok;
}
static bool dcomp_case(bool transparency, ID3D11Device* dev, ID3D11DeviceContext* dc,IDCompositionDevice* comp) {
  HWND parent=make(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,WS_POPUP|WS_CLIPCHILDREN,nullptr,100,100,240,160,blue);
  HWND under=make(0,WS_CHILD|WS_CLIPSIBLINGS,parent,20,20,200,120,red);
  HWND overlay=make(WS_EX_NOREDIRECTIONBITMAP|(transparency?WS_EX_TRANSPARENT:0),WS_CHILD|WS_CLIPSIBLINGS,parent,20,20,200,120,clear);
  IDCompositionTarget* target=nullptr;
  bool ok=parent&&under&&overlay&&ring(overlay);
  if(ok) {
    ShowWindow(under,SW_SHOWNA); ShowWindow(overlay,SW_SHOWNA); ShowWindow(parent,SW_SHOWNOACTIVATE); SetWindowPos(overlay,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW);
    RedrawWindow(parent,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_UPDATENOW);
    HRESULT hr=attach(dev,dc,comp,overlay,&target);
    pump();
    HDC gdi=GetDC(under); BOOL visible=PtVisible(gdi,100,60), ringVisible=PtVisible(gdi,20,20); ReleaseDC(under,gdi);
    const char* label=transparency?"dcomp-transparent":"dcomp-opaque";
    bool clipOk=visible && (!!ringVisible==transparency);
    bool deviceOk=SUCCEEDED(hr);
    printf("%s: GDI clipping %s\n",label,clipOk?"PASS":"FAIL");
    if(!clipOk || !deviceOk) printf("  hr %08lx gdi-hole %d gdi-ring %d\n",hr,visible,ringVisible);
    bool pixelsOk=sample(label,parent,blue,green,red);
    ok=deviceOk&&clipOk&&pixelsOk;
  }
  if(target) target->Release();
  if(parent) DestroyWindow(parent);
  pump(20);
  return ok;
}
static bool layer_case(bool nested) {
  HWND back=make(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,WS_POPUP,nullptr,100,100,240,160,blue);
  HWND parent=make(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_NOREDIRECTIONBITMAP,WS_POPUP|WS_CLIPCHILDREN,nullptr,100,100,240,160,clear);
  HWND under=make(WS_EX_LAYERED,WS_CHILD|WS_CLIPSIBLINGS,parent,20,20,200,120,red);
  HWND overlay=make(WS_EX_LAYERED,WS_CHILD|WS_CLIPSIBLINGS|WS_CLIPCHILDREN,parent,20,20,200,120,nested?clear:blue);
  HWND child=nested?make(0,WS_CHILD|WS_CLIPSIBLINGS,overlay,0,0,200,120,blue):nullptr;
  bool ok=back&&parent&&under&&overlay&&(!nested||child)&&ring(overlay);
  if(ok) ok=SetLayeredWindowAttributes(under,0,255,LWA_ALPHA)&&SetLayeredWindowAttributes(overlay,0,128,LWA_ALPHA);
  if(ok) {
    if(child) ShowWindow(child,SW_SHOWNA);
    ShowWindow(under,SW_SHOWNA); ShowWindow(overlay,SW_SHOWNA);
    ShowWindow(back,SW_SHOWNOACTIVATE); ShowWindow(parent,SW_SHOWNOACTIVATE); SetWindowPos(overlay,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW);
    RedrawWindow(back,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW);
    RedrawWindow(parent,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_UPDATENOW);
    pump();
    ok=sample(nested?"layer-nested":"layer",parent,blue,RGB(110,0,110),red);
    ShowWindow(overlay,SW_HIDE); RedrawWindow(parent,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_UPDATENOW); pump();
    ok=sample(nested?"layer-nested-hidden":"layer-hidden",parent,blue,red,red)&&ok;
  } else printf("layer setup failed %lu\n",GetLastError());
  if(parent) DestroyWindow(parent); if(back) DestroyWindow(back);
  pump(20);
  return ok;
}
int main(int argc, char**) {
  setvbuf(stdout,nullptr,_IONBF,0);
  SetProcessDPIAware();
  instance=GetModuleHandleW(nullptr);
  WNDCLASSW cls{}; cls.lpfnWndProc=paint; cls.hInstance=instance; cls.lpszClassName=L"RegionCompositionProbe";
  if(!RegisterClassW(&cls)) return 1;
  ID3D11Device* dev=nullptr; ID3D11DeviceContext* dc=nullptr; IDXGIDevice* dxgi=nullptr; IDCompositionDevice* comp=nullptr;
  HRESULT hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&dc);
  if(SUCCEEDED(hr)) hr=dev->QueryInterface(__uuidof(IDXGIDevice),(void**)&dxgi);
  if(SUCCEEDED(hr)) hr=DCompositionCreateDevice(dxgi,__uuidof(IDCompositionDevice),(void**)&comp);
  if(FAILED(hr)) return printf("DComp unavailable %08lx\n",hr),2;
  bool a=dcomp_case(true,dev,dc,comp), b=dcomp_case(false,dev,dc,comp), c=layer_case(false);
  if(argc>1) { puts("nested layer is diagnostic only"); layer_case(true); }
  comp->Release(); dxgi->Release(); dc->Release(); dev->Release();
  return a&&b&&c?0:3;
}
