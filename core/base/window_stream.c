/*
 * base/window_stream.c — see window_stream.h.
 *
 * Windows calls frame_arrived on a thread of its own for each image; it keeps the newest one
 * with the moment it came, so that a reader busy compressing the previous image does not
 * date the next one late. The reader copies the client area to memory the processor can read
 * (a staging texture) and from there to `pixels`.
 */
#include "base/window_stream.h"

#include <string.h>
#include <wchar.h>

#define COBJMACROS
#define INITGUID
/* The capture interfaces come with Windows 10 1903 and later (mingw defaults to 7). */
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#undef WINVER
#define WINVER 0x0A00
#undef NTDDI_VERSION
#define NTDDI_VERSION 0x0A00000C
#include <windows.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include <roapi.h>
#include <windows.graphics.capture.h>
#include <windows.graphics.capture.interop.h>
#include <winstring.h>

#include "base/arena.h"
#include "base/clock.h"
#include "base/thread.h"

typedef __x_ABI_CWindows_CGraphics_CCapture_CIGraphicsCaptureItem CaptureItem;
typedef __x_ABI_CWindows_CGraphics_CCapture_CIGraphicsCaptureSession CaptureSession;
typedef __x_ABI_CWindows_CGraphics_CCapture_CIGraphicsCaptureSession2 CaptureSession2;
typedef __x_ABI_CWindows_CGraphics_CCapture_CIGraphicsCaptureSession3 CaptureSession3;
typedef __x_ABI_CWindows_CGraphics_CCapture_CIDirect3D11CaptureFramePool FramePool;
typedef __x_ABI_CWindows_CGraphics_CCapture_CIDirect3D11CaptureFramePoolStatics2 FramePoolMaker;
typedef __x_ABI_CWindows_CGraphics_CCapture_CIDirect3D11CaptureFrame CaptureFrame;
typedef __x_ABI_CWindows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDevice WinrtDevice;
typedef __x_ABI_CWindows_CGraphics_CDirectX_CDirect3D11_CIDirect3DSurface WinrtSurface;
typedef __x_ABI_CWindows_CGraphics_CSizeInt32 ImageSize;
typedef __x_ABI_CWindows_CFoundation_CIClosable Closable;
typedef __FITypedEventHandler_2_Windows__CGraphics__CCapture__CDirect3D11CaptureFramePool_IInspectable
    ArrivedHandler;
typedef __FITypedEventHandler_2_Windows__CGraphics__CCapture__CDirect3D11CaptureFramePool_IInspectableVtbl
    ArrivedHandlerVtbl;

#define IID_CAPTURE_ITEM IID___x_ABI_CWindows_CGraphics_CCapture_CIGraphicsCaptureItem
#define IID_CAPTURE_SESSION2 IID___x_ABI_CWindows_CGraphics_CCapture_CIGraphicsCaptureSession2
#define IID_CAPTURE_SESSION3 IID___x_ABI_CWindows_CGraphics_CCapture_CIGraphicsCaptureSession3
#define IID_FRAME_POOL_MAKER \
    IID___x_ABI_CWindows_CGraphics_CCapture_CIDirect3D11CaptureFramePoolStatics2
#define IID_WINRT_DEVICE IID___x_ABI_CWindows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDevice
#define IID_CLOSABLE IID___x_ABI_CWindows_CFoundation_CIClosable
#define IID_ARRIVED_HANDLER \
    IID___FITypedEventHandler_2_Windows__CGraphics__CCapture__CDirect3D11CaptureFramePool_IInspectable

/* Interfaces mingw's headers do not have: IDirect3DDxgiInterfaceAccess, IAgileObject and
   IGraphicsCaptureSession5 (Windows 11 24H2). */
DEFINE_GUID(IID_DXGI_ACCESS, 0xA9B3D012, 0x3DF2, 0x4EE3, 0xB8, 0xD1, 0x86, 0x95, 0xF4, 0x57,
            0xD3, 0xC1);
DEFINE_GUID(IID_AGILE, 0x94EA2B94, 0xE9CC, 0x49E0, 0xC0, 0xFF, 0xEE, 0x64, 0xCA, 0x8F, 0x5B,
            0x90);
DEFINE_GUID(IID_CAPTURE_SESSION5, 0x67C0EA62, 0x1F85, 0x5061, 0x92, 0x5A, 0x23, 0x9B, 0xE0,
            0xAC, 0x09, 0xCB);

typedef struct DxgiAccess DxgiAccess;
typedef struct {
    HRESULT(STDMETHODCALLTYPE *QueryInterface)(DxgiAccess *, REFIID, void **);
    ULONG(STDMETHODCALLTYPE *AddRef)(DxgiAccess *);
    ULONG(STDMETHODCALLTYPE *Release)(DxgiAccess *);
    HRESULT(STDMETHODCALLTYPE *GetInterface)(DxgiAccess *, REFIID, void **);
} DxgiAccessVtbl;
struct DxgiAccess {
    DxgiAccessVtbl *lpVtbl;
};

typedef struct CaptureSession5 CaptureSession5;
typedef struct {
    HRESULT(STDMETHODCALLTYPE *QueryInterface)(CaptureSession5 *, REFIID, void **);
    ULONG(STDMETHODCALLTYPE *AddRef)(CaptureSession5 *);
    ULONG(STDMETHODCALLTYPE *Release)(CaptureSession5 *);
    void *inspectable[3];
    HRESULT(STDMETHODCALLTYPE *get_MinUpdateInterval)(CaptureSession5 *, INT64 *);
    HRESULT(STDMETHODCALLTYPE *put_MinUpdateInterval)(CaptureSession5 *, INT64);
} CaptureSession5Vtbl;
struct CaptureSession5 {
    CaptureSession5Vtbl *lpVtbl;
};

#define RELEASE(object)                          \
    do {                                         \
        if ((object) != nullptr) {               \
            (object)->lpVtbl->Release(object);   \
            (object) = nullptr;                  \
        }                                        \
    } while (false)

/* ------------------------------------------------------------------ the images arriving */

/* The object Windows calls. It may still be in a call when the stream is closed, so it has a
   life of its own (its arena), ended by its last Release. */
typedef struct {
    ArrivedHandler handler;     /* first: Windows only knows this part */
    volatile LONG references;
    Arena arena;
    HANDLE event;               /* an image arrived */
    Mutex lock;                 /* of what follows */
    bool is_closed;
    CaptureFrame *newest;       /* nullptr: none since the last read */
    uint64_t arrived;
} FrameSink;

static HRESULT STDMETHODCALLTYPE sink_query(ArrivedHandler *self, REFIID id, void **out) {
    if (IsEqualGUID(id, &IID_IUnknown) || IsEqualGUID(id, &IID_AGILE)
        || IsEqualGUID(id, &IID_ARRIVED_HANDLER)) {
        *out = self;
        self->lpVtbl->AddRef(self);
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE sink_add_reference(ArrivedHandler *self) {
    return (ULONG)InterlockedIncrement(&((FrameSink *)self)->references);
}

static ULONG STDMETHODCALLTYPE sink_release(ArrivedHandler *self) {
    FrameSink *sink = (FrameSink *)self;
    LONG left = InterlockedDecrement(&sink->references);
    if (left == 0) {
        CloseHandle(sink->event);
        Arena arena = sink->arena;      /* the sink lives in it */
        arena_free(&arena);
    }
    return (ULONG)left;
}

static HRESULT STDMETHODCALLTYPE frame_arrived(ArrivedHandler *self, FramePool *pool,
                                               IInspectable *arguments) {
    (void)arguments;
    uint64_t now = clock_counter();
    FrameSink *sink = (FrameSink *)self;
    mutex_lock(&sink->lock);
    CaptureFrame *frame = nullptr;
    while (!sink->is_closed && SUCCEEDED(pool->lpVtbl->TryGetNextFrame(pool, &frame))
           && frame != nullptr) {
        RELEASE(sink->newest);
        sink->newest = frame;
        sink->arrived = now;
        frame = nullptr;
        SetEvent(sink->event);
    }
    mutex_unlock(&sink->lock);
    return S_OK;
}

static ArrivedHandlerVtbl sink_functions = { sink_query, sink_add_reference, sink_release,
                                             frame_arrived };

static FrameSink *new_sink(void) {
    Arena arena;
    arena_init(&arena, sizeof(FrameSink));
    FrameSink *sink = arena_alloc(&arena, sizeof *sink);
    sink->handler.lpVtbl = &sink_functions;
    sink->references = 1;
    sink->arena = arena;
    sink->event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    mutex_init(&sink->lock);
    return sink;
}

/* ------------------------------------------------------------------ opening */

struct WindowStream {
    Arena arena;                /* the stream lives in it */
    HWND window;
    ID3D11Device *device;
    ID3D11DeviceContext *context;
    ID3D11Texture2D *staging;
    WinrtDevice *winrt_device;
    CaptureItem *item;
    FramePool *pool;
    CaptureSession *session;
    FrameSink *sink;
    EventRegistrationToken token;
    bool has_token;
    ImageSize size;             /* of the pool's images */
    Arena pixels_arena;
    uint8_t *pixels;
    int width;                  /* of `staging` and `pixels` */
    int height;
};

/* DXGI_FORMAT_B8G8R8A8_UNORM by its Windows Runtime name. */
#define POOL_FORMAT DirectXPixelFormat_B8G8R8A8UIntNormalized
constexpr int POOL_IMAGES = 3;  /* one held for the reader, one being read, one arriving */

/* The factory `id` of the Windows Runtime class `name`. */
static bool get_factory(const wchar_t *name, REFIID id, void **out) {
    HSTRING text;
    if (FAILED(WindowsCreateString(name, (UINT32)wcslen(name), &text))) {
        return false;
    }
    HRESULT result = RoGetActivationFactory(text, id, out);
    WindowsDeleteString(text);
    return SUCCEEDED(result);
}

/* Direct3D 11 is loaded here: the rest of asmdbg does not need it. */
static bool make_device(WindowStream *stream) {
    typedef HRESULT(WINAPI * WrapDevice)(IDXGIDevice *, IInspectable **);
    typedef void (*AnyFunction)(void);
    HMODULE library = LoadLibraryExW(L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (library == nullptr) {
        return false;
    }
    PFN_D3D11_CREATE_DEVICE create =
        (PFN_D3D11_CREATE_DEVICE)(AnyFunction)GetProcAddress(library, "D3D11CreateDevice");
    WrapDevice wrap =
        (WrapDevice)(AnyFunction)GetProcAddress(library, "CreateDirect3D11DeviceFromDXGIDevice");
    if (create == nullptr || wrap == nullptr
        || FAILED(create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                         D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                         &stream->device, nullptr, &stream->context))) {
        return false;
    }
    IDXGIDevice *dxgi = nullptr;
    IInspectable *wrapped = nullptr;
    bool is_made = SUCCEEDED(ID3D11Device_QueryInterface(stream->device, &IID_IDXGIDevice,
                                                         (void **)&dxgi))
                   && SUCCEEDED(wrap(dxgi, &wrapped))
                   && SUCCEEDED(IInspectable_QueryInterface(wrapped, &IID_WINRT_DEVICE,
                                                            (void **)&stream->winrt_device));
    RELEASE(wrapped);
    RELEASE(dxgi);
    return is_made;
}

static bool make_pool(WindowStream *stream) {
    IGraphicsCaptureItemInterop *interop = nullptr;
    if (!get_factory(L"Windows.Graphics.Capture.GraphicsCaptureItem",
                     &IID_IGraphicsCaptureItemInterop, (void **)&interop)) {
        return false;
    }
    HRESULT result = IGraphicsCaptureItemInterop_CreateForWindow(
        interop, stream->window, &IID_CAPTURE_ITEM, (void **)&stream->item);
    RELEASE(interop);
    FramePoolMaker *maker = nullptr;
    if (FAILED(result) || FAILED(stream->item->lpVtbl->get_Size(stream->item, &stream->size))
        || !get_factory(L"Windows.Graphics.Capture.Direct3D11CaptureFramePool",
                        &IID_FRAME_POOL_MAKER, (void **)&maker)) {
        return false;
    }
    result = maker->lpVtbl->CreateFreeThreaded(maker, stream->winrt_device,
                                               POOL_FORMAT, POOL_IMAGES,
                                               stream->size, &stream->pool);
    RELEASE(maker);
    return SUCCEEDED(result);
}

/* What the session can leave out, each on the systems that have it: the mouse pointer, the
   border around the window and the 16 ms Windows keeps between images. */
static void set_options(CaptureSession *session) {
    constexpr INT64 ONE_MILLISECOND = 10'000;
    CaptureSession2 *with_cursor;
    if (SUCCEEDED(session->lpVtbl->QueryInterface(session, &IID_CAPTURE_SESSION2,
                                                  (void **)&with_cursor))) {
        with_cursor->lpVtbl->put_IsCursorCaptureEnabled(with_cursor, FALSE);
        RELEASE(with_cursor);
    }
    CaptureSession3 *with_border;
    if (SUCCEEDED(session->lpVtbl->QueryInterface(session, &IID_CAPTURE_SESSION3,
                                                  (void **)&with_border))) {
        with_border->lpVtbl->put_IsBorderRequired(with_border, FALSE);
        RELEASE(with_border);
    }
    CaptureSession5 *with_interval;
    if (SUCCEEDED(session->lpVtbl->QueryInterface(session, &IID_CAPTURE_SESSION5,
                                                  (void **)&with_interval))) {
        with_interval->lpVtbl->put_MinUpdateInterval(with_interval, ONE_MILLISECOND);
        RELEASE(with_interval);
    }
}

/* Starts the Windows Runtime for every thread of the process, once and until its end: with
   RoInitialize and RoUninitialize around each stream, Windows unloaded GraphicsCapture.dll
   while a thread of that library was still running in it. */
static bool start_runtime(void) {
    static Mutex lock;
    static bool is_started;
    mutex_lock(&lock);
    CO_MTA_USAGE_COOKIE ignored;
    is_started = is_started || SUCCEEDED(CoIncrementMTAUsage(&ignored));
    bool result = is_started;
    mutex_unlock(&lock);
    return result;
}

static bool start(WindowStream *stream) {
    if (!start_runtime() || !make_device(stream) || !make_pool(stream)) {
        return false;
    }
    stream->sink = new_sink();
    stream->has_token = SUCCEEDED(stream->pool->lpVtbl->add_FrameArrived(
        stream->pool, &stream->sink->handler, &stream->token));
    if (!stream->has_token || FAILED(stream->pool->lpVtbl->CreateCaptureSession(
                                  stream->pool, stream->item, &stream->session))) {
        return false;
    }
    set_options(stream->session);
    return SUCCEEDED(stream->session->lpVtbl->StartCapture(stream->session));
}

WindowStream *window_stream_open(void *window) {
    Arena arena;
    arena_init(&arena, sizeof(WindowStream));
    WindowStream *stream = arena_alloc(&arena, sizeof *stream);
    stream->arena = arena;
    stream->window = window;
    arena_init(&stream->pixels_arena, 4096);
    if (!start(stream)) {
        window_stream_close(stream);
        return nullptr;
    }
    return stream;
}

static void close_object(IInspectable *object) {
    Closable *closable;
    if (object != nullptr
        && SUCCEEDED(IInspectable_QueryInterface(object, &IID_CLOSABLE, (void **)&closable))) {
        closable->lpVtbl->Close(closable);
        RELEASE(closable);
    }
}

/* Ends the capture and frees the stream (on a thread of its own: see window_stream_close). */
static DWORD WINAPI end_stream(void *argument) {
    constexpr DWORD SETTLING_MS = 300;
    WindowStream *stream = argument;
    if (!IsWindow(stream->window)) {
        /* Windows is ending the capture of a window that is gone; a Close at the same time
           never returned in 1 of 20 tries, and always did after a moment */
        Sleep(SETTLING_MS);
    }
    if (stream->has_token) {
        stream->pool->lpVtbl->remove_FrameArrived(stream->pool, stream->token);
    }
    close_object((IInspectable *)stream->session);
    close_object((IInspectable *)stream->pool);
    if (stream->sink != nullptr) {
        sink_release(&stream->sink->handler);
    }
    RELEASE(stream->session);
    RELEASE(stream->pool);
    RELEASE(stream->item);
    RELEASE(stream->winrt_device);
    RELEASE(stream->staging);
    RELEASE(stream->context);
    RELEASE(stream->device);
    arena_free(&stream->pixels_arena);
    Arena arena = stream->arena;        /* the stream lives in it */
    arena_free(&arena);
    return 0;
}

void window_stream_close(WindowStream *stream) {
    constexpr DWORD LONGEST_MS = 3000;
    if (stream->sink != nullptr) {
        mutex_lock(&stream->sink->lock);
        stream->sink->is_closed = true;
        RELEASE(stream->sink->newest);
        mutex_unlock(&stream->sink->lock);
    }
    /* The end asks a Windows service, which may not answer: whoever closes waits a little and
       goes on without it. */
    HANDLE thread = CreateThread(nullptr, 0, end_stream, stream, 0, nullptr);
    if (thread != nullptr) {
        (void)WaitForSingleObject(thread, LONGEST_MS);
        CloseHandle(thread);
    }
}

/* ------------------------------------------------------------------ reading */

bool window_stream_wait(WindowStream *stream, double seconds, uint64_t *arrived) {
    DWORD milliseconds = seconds > 0 ? (DWORD)(seconds * 1000.0 + 0.5) : 0;
    if (WaitForSingleObject(stream->sink->event, milliseconds) != WAIT_OBJECT_0) {
        return false;
    }
    mutex_lock(&stream->sink->lock);
    bool has_image = stream->sink->newest != nullptr;
    *arrived = stream->sink->arrived;
    mutex_unlock(&stream->sink->lock);
    return has_image;
}

/* Makes `staging` and `pixels` hold width x height. */
static bool make_room(WindowStream *stream, int width, int height) {
    if (stream->staging != nullptr && width == stream->width && height == stream->height) {
        return true;
    }
    RELEASE(stream->staging);
    D3D11_TEXTURE2D_DESC description = {
        .Width = (UINT)width, .Height = (UINT)height, .MipLevels = 1, .ArraySize = 1,
        .Format = DXGI_FORMAT_B8G8R8A8_UNORM, .SampleDesc = { 1, 0 },
        .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ,
    };
    if (FAILED(ID3D11Device_CreateTexture2D(stream->device, &description, nullptr,
                                            &stream->staging))) {
        return false;
    }
    size_t bytes = (size_t)width * (size_t)height * 4;
    arena_free(&stream->pixels_arena);
    arena_init(&stream->pixels_arena, bytes);
    stream->pixels = arena_alloc(&stream->pixels_arena, bytes);
    stream->width = width;
    stream->height = height;
    return true;
}

/* The client area inside an image of the window, whose corner is the corner of the window
   as it is seen (without the invisible borders of Windows 10 and 11). */
static bool client_part(HWND window, const D3D11_TEXTURE2D_DESC *image, D3D11_BOX *part) {
    RECT client;
    RECT seen;
    POINT origin = { 0, 0 };
    if (IsIconic(window) || !GetClientRect(window, &client) || !ClientToScreen(window, &origin)
        || FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &seen,
                                        sizeof seen))) {
        return false;
    }
    LONG left = origin.x > seen.left ? origin.x - seen.left : 0;
    LONG top = origin.y > seen.top ? origin.y - seen.top : 0;
    LONG right = left + client.right;
    LONG bottom = top + client.bottom;
    right = right > (LONG)image->Width ? (LONG)image->Width : right;
    bottom = bottom > (LONG)image->Height ? (LONG)image->Height : bottom;
    if (right <= left || bottom <= top) {
        return false;
    }
    *part = (D3D11_BOX){ (UINT)left, (UINT)top, 0, (UINT)right, (UINT)bottom, 1 };
    return true;
}

/* Copies the client area of `texture` to `pixels`. */
static WindowStreamResult copy_image(WindowStream *stream, ID3D11Texture2D *texture) {
    D3D11_TEXTURE2D_DESC description;
    ID3D11Texture2D_GetDesc(texture, &description);
    D3D11_BOX part;
    if (!client_part(stream->window, &description, &part)) {
        return WINDOW_STREAM_SKIPPED;
    }
    if (!make_room(stream, (int)(part.right - part.left), (int)(part.bottom - part.top))) {
        return WINDOW_STREAM_LOST;
    }
    ID3D11Resource *staging = (ID3D11Resource *)stream->staging;
    ID3D11DeviceContext_CopySubresourceRegion(stream->context, staging, 0, 0, 0, 0,
                                              (ID3D11Resource *)texture, 0, &part);
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (FAILED(ID3D11DeviceContext_Map(stream->context, staging, 0, D3D11_MAP_READ, 0,
                                       &mapped))) {
        return WINDOW_STREAM_LOST;
    }
    size_t row = (size_t)stream->width * 4;
    for (int y = 0; y < stream->height; y++) {
        memcpy(stream->pixels + (size_t)y * row,
               (const uint8_t *)mapped.pData + (size_t)y * mapped.RowPitch, row);
    }
    ID3D11DeviceContext_Unmap(stream->context, staging, 0);
    return WINDOW_STREAM_READ;
}

static WindowStreamResult read_frame(WindowStream *stream, CaptureFrame *frame) {
    ImageSize size;
    if (FAILED(frame->lpVtbl->get_ContentSize(frame, &size))) {
        return WINDOW_STREAM_LOST;
    }
    if (size.Width != stream->size.Width || size.Height != stream->size.Height) {
        /* the window changed size: this image is cut or padded, the next ones are not */
        if (size.Width <= 0 || size.Height <= 0) {
            return WINDOW_STREAM_SKIPPED;
        }
        stream->size = size;
        HRESULT result = stream->pool->lpVtbl->Recreate(stream->pool, stream->winrt_device,
                                                        POOL_FORMAT, POOL_IMAGES, size);
        return SUCCEEDED(result) ? WINDOW_STREAM_SKIPPED : WINDOW_STREAM_LOST;
    }
    WinrtSurface *surface = nullptr;
    DxgiAccess *access = nullptr;
    ID3D11Texture2D *texture = nullptr;
    WindowStreamResult result = WINDOW_STREAM_LOST;
    if (SUCCEEDED(frame->lpVtbl->get_Surface(frame, &surface))
        && SUCCEEDED(surface->lpVtbl->QueryInterface(surface, &IID_DXGI_ACCESS,
                                                     (void **)&access))
        && SUCCEEDED(access->lpVtbl->GetInterface(access, &IID_ID3D11Texture2D,
                                                  (void **)&texture))) {
        result = copy_image(stream, texture);
    }
    RELEASE(texture);
    RELEASE(access);
    RELEASE(surface);
    return result;
}

WindowStreamResult window_stream_read(WindowStream *stream, WindowImage *image) {
    mutex_lock(&stream->sink->lock);
    CaptureFrame *frame = stream->sink->newest;
    stream->sink->newest = nullptr;
    uint64_t arrived = stream->sink->arrived;
    mutex_unlock(&stream->sink->lock);
    if (frame == nullptr) {
        return WINDOW_STREAM_SKIPPED;
    }
    WindowStreamResult result = read_frame(stream, frame);
    RELEASE(frame);
    *image = (WindowImage){ stream->pixels, stream->width, stream->height, arrived };
    return result;
}
