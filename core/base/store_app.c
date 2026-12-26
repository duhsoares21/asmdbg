/*
 * base/store_app.c — see store_app.h. mingw has no header for Windows.Services.Store: the
 * three interfaces below are the part used here, in the order of the Windows SDK's
 * windows.services.store.h.
 */
#include "base/store_app.h"

#define COBJMACROS
/* The Store interfaces and the package functions come with Windows 10. */
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#undef WINVER
#define WINVER 0x0A00
#undef NTDDI_VERSION
#define NTDDI_VERSION 0x0A00000C
#define INITGUID
#include <windows.h>
#include <appmodel.h>
/* Windows calls one of the states of an operation Error, like base/error's type. */
#define Error AsyncStatusError
#include <asyncinfo.h>
#undef Error
#include <roapi.h>
#include <winstring.h>

#include "base/clock.h"
#include "base/thread.h"

constexpr double ANSWER_TIMEOUT_SECONDS = 10.0;
constexpr double POLL_SECONDS = 0.005;
/* Windows dates count 100 ns from 1601; ours, seconds from 1970. */
constexpr int64_t TICKS_PER_SECOND = 10000000;
constexpr int64_t SECONDS_1601_TO_1970 = 11644473600;

static const wchar_t CONTEXT_CLASS[] = L"Windows.Services.Store.StoreContext";

DEFINE_GUID(IID_STORE_CONTEXT_STATICS, 0x9C06EE5F, 0x15C0, 0x4E72, 0x93, 0x30, 0xD6, 0x19, 0x1C,
            0xEB, 0xD1, 0x9C);

typedef struct AppLicense AppLicense;
typedef struct {
    HRESULT(STDMETHODCALLTYPE *QueryInterface)(AppLicense *, REFIID, void **);
    ULONG(STDMETHODCALLTYPE *AddRef)(AppLicense *);
    ULONG(STDMETHODCALLTYPE *Release)(AppLicense *);
    void *inspectable[3];
    void *get_SkuStoreId;
    HRESULT(STDMETHODCALLTYPE *get_IsActive)(AppLicense *, boolean *);
    HRESULT(STDMETHODCALLTYPE *get_IsTrial)(AppLicense *, boolean *);
    HRESULT(STDMETHODCALLTYPE *get_ExpirationDate)(AppLicense *, INT64 *);
} AppLicenseVtbl;
struct AppLicense {
    AppLicenseVtbl *lpVtbl;
};

/* IAsyncOperation<StoreAppLicense> */
typedef struct LicenseOperation LicenseOperation;
typedef struct {
    HRESULT(STDMETHODCALLTYPE *QueryInterface)(LicenseOperation *, REFIID, void **);
    ULONG(STDMETHODCALLTYPE *AddRef)(LicenseOperation *);
    ULONG(STDMETHODCALLTYPE *Release)(LicenseOperation *);
    void *inspectable[3];
    void *put_Completed;
    void *get_Completed;
    HRESULT(STDMETHODCALLTYPE *GetResults)(LicenseOperation *, AppLicense **);
} LicenseOperationVtbl;
struct LicenseOperation {
    LicenseOperationVtbl *lpVtbl;
};

typedef struct StoreContext StoreContext;
typedef struct {
    HRESULT(STDMETHODCALLTYPE *QueryInterface)(StoreContext *, REFIID, void **);
    ULONG(STDMETHODCALLTYPE *AddRef)(StoreContext *);
    ULONG(STDMETHODCALLTYPE *Release)(StoreContext *);
    void *inspectable[3];
    void *get_User;
    void *add_OfflineLicensesChanged;
    void *remove_OfflineLicensesChanged;
    void *GetCustomerPurchaseIdAsync;
    void *GetCustomerCollectionsIdAsync;
    HRESULT(STDMETHODCALLTYPE *GetAppLicenseAsync)(StoreContext *, LicenseOperation **);
} StoreContextVtbl;
struct StoreContext {
    StoreContextVtbl *lpVtbl;
};

typedef struct ContextMaker ContextMaker;
typedef struct {
    HRESULT(STDMETHODCALLTYPE *QueryInterface)(ContextMaker *, REFIID, void **);
    ULONG(STDMETHODCALLTYPE *AddRef)(ContextMaker *);
    ULONG(STDMETHODCALLTYPE *Release)(ContextMaker *);
    void *inspectable[3];
    HRESULT(STDMETHODCALLTYPE *GetDefault)(ContextMaker *, StoreContext **);
} ContextMakerVtbl;
struct ContextMaker {
    ContextMakerVtbl *lpVtbl;
};

/* The Windows Runtime stays on until the process ends, as in base/window_stream. */
static HRESULT start_runtime(void) {
    static Mutex lock;
    static bool is_started;
    mutex_lock(&lock);
    CO_MTA_USAGE_COOKIE ignored;
    HRESULT result = is_started ? S_OK : CoIncrementMTAUsage(&ignored);
    is_started = SUCCEEDED(result);
    mutex_unlock(&lock);
    return result;
}

static HRESULT open_context(StoreContext **context) {
    HSTRING_HEADER header;
    HSTRING name;
    HRESULT result = WindowsCreateStringReference(
        CONTEXT_CLASS, sizeof CONTEXT_CLASS / sizeof CONTEXT_CLASS[0] - 1, &header, &name);
    ContextMaker *maker = nullptr;
    if (SUCCEEDED(result)) {
        result = RoGetActivationFactory(name, &IID_STORE_CONTEXT_STATICS, (void **)&maker);
    }
    if (SUCCEEDED(result)) {
        result = maker->lpVtbl->GetDefault(maker, context);
        maker->lpVtbl->Release(maker);
    }
    return result;
}

static HRESULT wait_for(LicenseOperation *operation) {
    IAsyncInfo *info = nullptr;
    HRESULT result = operation->lpVtbl->QueryInterface(operation, &IID_IAsyncInfo, (void **)&info);
    if (FAILED(result)) {
        return result;
    }
    double waited = 0;
    AsyncStatus status = Started;
    while (SUCCEEDED(result = IAsyncInfo_get_Status(info, &status)) && status == Started
           && waited < ANSWER_TIMEOUT_SECONDS) {
        clock_sleep(POLL_SECONDS);
        waited += POLL_SECONDS;
    }
    if (SUCCEEDED(result) && status == Started) {
        IAsyncInfo_Cancel(info);
        result = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    } else if (SUCCEEDED(result) && status != Completed) {
        HRESULT reason = E_ABORT;
        IAsyncInfo_get_ErrorCode(info, &reason);
        result = FAILED(reason) ? reason : E_ABORT;
    }
    IAsyncInfo_Release(info);
    return result;
}

static HRESULT read_license(AppLicense *answer, StoreAppLicense *license) {
    boolean is_active = FALSE;
    boolean is_trial = FALSE;
    INT64 expires = 0;
    HRESULT result = answer->lpVtbl->get_IsActive(answer, &is_active);
    if (SUCCEEDED(result)) {
        result = answer->lpVtbl->get_IsTrial(answer, &is_trial);
    }
    if (SUCCEEDED(result)) {
        result = answer->lpVtbl->get_ExpirationDate(answer, &expires);
    }
    *license = (StoreAppLicense){
        .is_active = is_active,
        .is_trial = is_trial,
        .expires = expires / TICKS_PER_SECOND - SECONDS_1601_TO_1970,
    };
    return result;
}

static HRESULT ask(StoreAppLicense *license) {
    HRESULT result = start_runtime();
    if (FAILED(result)) {
        return result;
    }
    StoreContext *context = nullptr;
    result = open_context(&context);
    if (FAILED(result)) {
        return result;
    }
    LicenseOperation *operation = nullptr;
    result = context->lpVtbl->GetAppLicenseAsync(context, &operation);
    if (SUCCEEDED(result)) {
        result = wait_for(operation);
        AppLicense *answer = nullptr;
        if (SUCCEEDED(result)) {
            result = operation->lpVtbl->GetResults(operation, &answer);
        }
        if (SUCCEEDED(result) && answer == nullptr) {
            result = E_POINTER;
        }
        if (SUCCEEDED(result)) {
            result = read_license(answer, license);
            answer->lpVtbl->Release(answer);
        }
        operation->lpVtbl->Release(operation);
    }
    context->lpVtbl->Release(context);
    return result;
}

bool store_app_license(StoreAppLicense *license, Error *error) {
    UINT32 length = 0;
    if (GetCurrentPackageFullName(&length, nullptr) == APPMODEL_ERROR_NO_PACKAGE) {
        error_set(error, "o programa não está rodando pelo pacote instalado");
        return false;
    }
    HRESULT result = ask(license);
    if (FAILED(result)) {
        error_set(error, "a Microsoft Store não respondeu (erro 0x%08lX)", (unsigned long)result);
        return false;
    }
    return true;
}

typedef LONG(WINAPI *PackageOriginFunction)(PCWSTR full_name, PackageOrigin *origin);

bool store_app_is_from_store(void) {
    /* mingw's import library does not have it. The cast through void (*)(void) is how gcc
       accepts what GetProcAddress returns. */
    PackageOriginFunction package_origin = (PackageOriginFunction)(void (*)(void))GetProcAddress(
        GetModuleHandleW(L"kernelbase.dll"), "GetStagedPackageOrigin");
    wchar_t name[128];          /* PACKAGE_FULL_NAME_MAX_LENGTH, which mingw lacks, is 127 */
    UINT32 length = sizeof name / sizeof name[0];
    PackageOrigin origin = PackageOrigin_Unknown;
    return package_origin != nullptr && GetCurrentPackageFullName(&length, name) == ERROR_SUCCESS
           && package_origin(name, &origin) == ERROR_SUCCESS
           && origin == PackageOrigin_Store;
}
