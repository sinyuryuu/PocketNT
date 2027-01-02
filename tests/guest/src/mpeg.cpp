// The legacy DirectShow MPEG class must resolve to the inbox DTV-DVD decoder
// through the kernel's pntmpeg alias.
#include <windows.h>
#include <dshow.h>
#include <wmcodecdsp.h>
#include <amvideo.h>
#include <stdio.h>
#include <wchar.h>

// A 1-second, 1280x72060 MPEG-1 testsrc clip, made with:
//   ffmpeg -f lavfi -i testsrc=size=1280x720:rate=60 -frames:v 60 -an \
//          -c:v mpeg1video -r 60 -b:v 2M -g 30 -bf 2 -f mpeg mpeg1.mpg
static const wchar_t kClip[] = L"C:\\t\\mpeg1.mpg";

static bool contains_ignore_case(const wchar_t* text, const wchar_t* part) {
    const size_t n = wcslen(part);
    for (; *text; ++text) if (_wcsnicmp(text, part, n) == 0) return true;
    return false;
}

static bool class_from_pntmpeg(const wchar_t* clsid) {
    wchar_t path[128] = L"";
    wcscpy(path, L"CLSID\\");
    wcscat(path, clsid);
    wcscat(path, L"\\InprocServer32");
    wchar_t value[512] = L"";
    DWORD bytes = sizeof value;
    return RegGetValueW(HKEY_CLASSES_ROOT, path, nullptr, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ,
                        nullptr, value, &bytes) == ERROR_SUCCESS &&
           contains_ignore_case(value, L"pntmpeg.dll");
}

static void free_media_type(AM_MEDIA_TYPE* type) {
    if (!type) return;
    if (type->cbFormat && type->pbFormat) CoTaskMemFree(type->pbFormat);
    CoTaskMemFree(type);
}

static bool pin_has_major(IPin* pin, const GUID& major) {
    IEnumMediaTypes* types = nullptr;
    if (FAILED(pin->EnumMediaTypes(&types)) || !types) return false;
    AM_MEDIA_TYPE* type = nullptr;
    bool found = false;
    while (!found && types->Next(1, &type, nullptr) == S_OK) {
        found = type && type->majortype == major;
        free_media_type(type);
    }
    types->Release();
    return found;
}

static IPin* find_pin(IBaseFilter* filter, PIN_DIRECTION direction, const GUID* major) {
    IEnumPins* pins = nullptr;
    if (FAILED(filter->EnumPins(&pins)) || !pins) return nullptr;
    IPin* pin = nullptr;
    IPin* found = nullptr;
    while (!found && pins->Next(1, &pin, nullptr) == S_OK) {
        PIN_DIRECTION actual = PINDIR_INPUT;
        if (SUCCEEDED(pin->QueryDirection(&actual)) && actual == direction &&
            (!major || pin_has_major(pin, *major))) {
            found = pin;
            pin = nullptr;
        }
        if (pin) pin->Release();
    }
    pins->Release();
    return found;
}

static bool connect_pins(IGraphBuilder* graph, IPin* out, IPin* in) {
    const bool ok = out && in && SUCCEEDED(graph->Connect(out, in));
    if (out) out->Release();
    if (in) in->Release();
    return ok;
}

static void log_graph_filters(IGraphBuilder* graph) {
    IEnumFilters* filters = nullptr;
    if (!graph || FAILED(graph->EnumFilters(&filters)) || !filters) return;
    IBaseFilter* filter = nullptr;
    while (filters->Next(1, &filter, nullptr) == S_OK) {
        FILTER_INFO info = {};
        if (SUCCEEDED(filter->QueryFilterInfo(&info))) {
            CLSID id = {};
            filter->GetClassID(&id);
            fprintf(stderr, "mpeg filter: %ls %08lx-%04x\n", info.achName,
                    static_cast<unsigned long>(id.Data1), id.Data2);
            if (info.pGraph) info.pGraph->Release();
        }
        filter->Release();
    }
    filters->Release();
}

static bool decode_one_second() {
    IGraphBuilder* graph = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_IGraphBuilder,
                                reinterpret_cast<void**>(&graph))))
        return false;

    IBaseFilter* source = nullptr;
    IBaseFilter* splitter = nullptr;
    IBaseFilter* decoder = nullptr;
    IBaseFilter* renderer = nullptr;
    IMediaControl* control = nullptr;
    IMediaEvent* events = nullptr;
    HRESULT render_hr = E_FAIL;
    HRESULT run_hr = E_FAIL;
    HRESULT wait_hr = E_FAIL;
    long event_code = -1;
    bool ok = false;

    if (SUCCEEDED(graph->AddSourceFilter(kClip, L"MPEG-1 source", &source)) &&
        SUCCEEDED(CoCreateInstance(CLSID_MPEG1Splitter, nullptr, CLSCTX_INPROC_SERVER, IID_IBaseFilter,
                                   reinterpret_cast<void**>(&splitter))) &&
        SUCCEEDED(CoCreateInstance(CLSID_CMpegVideoCodec, nullptr, CLSCTX_INPROC_SERVER, IID_IBaseFilter,
                                   reinterpret_cast<void**>(&decoder))) &&
        SUCCEEDED(graph->AddFilter(splitter, L"MPEG-1 splitter")) &&
        SUCCEEDED(graph->AddFilter(decoder, L"MPEG video decoder"))) {
        ok = connect_pins(graph,
                          find_pin(source, PINDIR_OUTPUT, nullptr),
                          find_pin(splitter, PINDIR_INPUT, nullptr));
    }
    if (ok) {
        ok = connect_pins(graph,
                          find_pin(splitter, PINDIR_OUTPUT, &MEDIATYPE_Video),
                          find_pin(decoder, PINDIR_INPUT, &MEDIATYPE_Video));
    }
    if (ok) {
        // Add the renderer that GraphBuilder::Render uses here (VMR-7) and
        // connect it directly. Render's intelligent-connect search can try a
        // filter that is already upstream and return VFW_E_CIRCULAR_GRAPH.
        render_hr = CoCreateInstance(CLSID_VideoMixingRenderer, nullptr, CLSCTX_INPROC_SERVER, IID_IBaseFilter,
                                     reinterpret_cast<void**>(&renderer));
        if (SUCCEEDED(render_hr)) render_hr = graph->AddFilter(renderer, L"Video Renderer");
        if (SUCCEEDED(render_hr)) {
            IPin* output = find_pin(decoder, PINDIR_OUTPUT, &MEDIATYPE_Video);
            IPin* input = find_pin(renderer, PINDIR_INPUT, nullptr);
            render_hr = output && input ? graph->Connect(output, input) : E_FAIL;
            if (output) output->Release();
            if (input) input->Release();
        }
        ok = SUCCEEDED(render_hr);
    }
    if (ok) {
        ok = SUCCEEDED(graph->QueryInterface(IID_IMediaControl, reinterpret_cast<void**>(&control))) &&
             SUCCEEDED(graph->QueryInterface(IID_IMediaEvent, reinterpret_cast<void**>(&events)));
    }

    LONG not_dropped = 0;
    int drawn = 0;
    if (ok) {
        run_hr = control->Run();
        ok = SUCCEEDED(run_hr);
    }
    if (ok) {
        wait_hr = events->WaitForCompletion(30000, &event_code);
        ok = SUCCEEDED(wait_hr);
        // IQualProp resets its counters when the graph stops. Read the frame
        // counts while the renderer is still running.
        if (ok) {
            IEnumFilters* filters = nullptr;
            if (SUCCEEDED(graph->EnumFilters(&filters)) && filters) {
                IBaseFilter* filter = nullptr;
                while (filters->Next(1, &filter, nullptr) == S_OK) {
                    IQualProp* quality = nullptr;
                    if (SUCCEEDED(filter->QueryInterface(IID_IQualProp, reinterpret_cast<void**>(&quality))) && quality) {
                        int frames = 0;
                        quality->get_FramesDrawn(&frames);
                        drawn += frames;
                        quality->Release();
                    }
                    IAMDroppedFrames* dropped_frames = nullptr;
                    if (SUCCEEDED(filter->QueryInterface(IID_IAMDroppedFrames,
                                                         reinterpret_cast<void**>(&dropped_frames))) && dropped_frames) {
                        LONG n = 0;
                        dropped_frames->GetNumNotDropped(&n);
                        not_dropped += n;
                        dropped_frames->Release();
                    }
                    filter->Release();
                }
                filters->Release();
            }
        }
        control->Stop();
    }

    const bool frames = ok && (drawn > 0 || not_dropped > 0);
    if (!frames) {
        fprintf(stderr, "mpeg diagnostic: render %08lx, run %08lx, wait %08lx, event %ld, drawn %d, not dropped %ld\n",
                static_cast<unsigned long>(render_hr), static_cast<unsigned long>(run_hr),
                static_cast<unsigned long>(wait_hr), event_code, drawn, not_dropped);
        log_graph_filters(graph);
    }

    if (control) control->Release();
    if (events) events->Release();
    if (renderer) renderer->Release();
    if (decoder) decoder->Release();
    if (splitter) splitter->Release();
    if (source) source->Release();
    if (graph) graph->Release();

    return frames;
}

int main() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    printf("DTV class is from pntmpeg: %d\n", class_from_pntmpeg(L"{212690FB-83E5-4526-8FD7-74478B7939CD}"));
    printf("MPEG MFT class is from pntmpeg: %d\n",
           class_from_pntmpeg(L"{2D709E52-123F-49B5-9CBC-9AF5CDE28FB9}"));

    wchar_t target[80] = L"";
    DWORD bytes = sizeof target;
    const LONG alias = RegGetValueW(HKEY_CLASSES_ROOT, L"CLSID\\{FEB50740-7BEF-11CE-9BD9-0000E202599C}\\TreatAs",
                                    nullptr, RRF_RT_REG_SZ, nullptr, target, &bytes);
    printf("legacy class redirects to DTV: %d\n",
           alias == ERROR_SUCCESS && _wcsicmp(target, L"{212690FB-83E5-4526-8FD7-74478B7939CD}") == 0);

    IBaseFilter* filter = nullptr;
    const HRESULT hr = CoCreateInstance(CLSID_CMpegVideoCodec, nullptr, CLSCTX_INPROC_SERVER, IID_IBaseFilter,
                                        reinterpret_cast<void**>(&filter));
    printf("legacy class instantiates: %08lx\n", static_cast<unsigned long>(hr));
    if (SUCCEEDED(hr)) {
        CLSID id;
        printf("legacy class is DTV: %d\n",
               SUCCEEDED(filter->GetClassID(&id)) && IsEqualCLSID(id, CLSID_CMPEG2VidDecoderDS));
        filter->Release();
    }

    printf("MPEG-1 picture decoded: %d\n", decode_one_second());

    CoUninitialize();
    return 0;
}
