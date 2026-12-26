/*
 * update/update.c — see update.h. The signed text is read again from update.json each time it
 * is used, so an edited file is worth nothing.
 */
#include "update/update.h"

#include "base/app_folder.h"
#include "base/clock.h"
#include "base/file.h"
#include "base/json.h"
#include "base/process.h"
#include "base/sha256.h"
#include "base/signed_text.h"

constexpr int64_t CHECK_EVERY = 24 * 60 * 60;
constexpr int64_t RETRY_AFTER = 60 * 60;
constexpr int SERVER_TIMEOUT_MS = 10000;
constexpr size_t SHA256_DIGITS = 64;

static const char USER_AGENT[] = "asmdbg-update/" ASMDBG_VERSION;
static const char STATE_FILE[] = "update.json";
static const char INSTALLER_PREFIX[] = "asmdbg-setup-";

bool update_context(Arena *arena, UpdateContext *context) {
    Str key = STR_LIT(ASMDBG_UPDATE_PUBLIC_KEY);
    if (key.length == 0) {
        return false;
    }
    *context = (UpdateContext){
        .server = STR_LIT(ASMDBG_LICENSE_SERVER),
        .public_key = signed_text_key(arena, key),
        .folder = file_join(arena, app_folder(arena), STR_LIT("update")),
        .version = STR_LIT(ASMDBG_VERSION),
        .now = clock_unix_time(),
    };
    return true;
}

/* ------------------------------------------------------------------ versions */

typedef struct {
    int parts[3];               /* major, minor, patch */
} Version;

/* Reads "N.N.N", each number with up to four digits. The version becomes part of a file name,
   so nothing else is accepted. */
static bool read_version(Str text, Version *version) {
    size_t at = 0;
    for (size_t i = 0; i < 3; i++) {
        size_t start = at;
        int number = 0;
        while (at < text.length && text.data[at] >= '0' && text.data[at] <= '9') {
            number = number * 10 + (text.data[at] - '0');
            at += 1;
            if (at - start > 4) {
                return false;
            }
        }
        bool is_followed = i < 2 ? at < text.length && text.data[at] == '.' : at == text.length;
        if (at == start || !is_followed) {
            return false;
        }
        at += 1;
        version->parts[i] = number;
    }
    return true;
}

static bool is_newer(const Version *a, const Version *b) {
    for (size_t i = 0; i < 3; i++) {
        if (a->parts[i] != b->parts[i]) {
            return a->parts[i] > b->parts[i];
        }
    }
    return false;
}

/* ------------------------------------------------------------------ what was published */

typedef struct {
    Str version;
    Version number;
    Str url;
    Str sha256;
    int64_t size;
    Str notes;
} Release;

static bool is_sha256(Str text) {
    bool is_hex = text.length == SHA256_DIGITS;
    for (size_t i = 0; is_hex && i < text.length; i++) {
        char c = text.data[i];
        is_hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    }
    return is_hex;
}

static Version own_version(const UpdateContext *context) {
    Version own = { 0 };
    (void)read_version(context->version, &own);     /* CMake only accepts numbers there */
    return own;
}

static bool read_release(Arena *arena, const UpdateContext *context, Str text, Release *release,
                         Error *error) {
    Str payload;
    if (!signed_text_read(arena, text, context->public_key, &payload)) {
        error_set(error, "o aviso de atualização não foi assinado pelo asmdbg");
        return false;
    }
    Value *object;
    if (!json_parse(arena, payload, &object, error)) {
        error_prefix(error, "aviso de atualização ilegível");
        return false;
    }
    *release = (Release){
        .version = value_object_text(object, STR_LIT("version")),
        .url = value_object_text(object, STR_LIT("url")),
        .sha256 = value_object_text(object, STR_LIT("sha256")),
        .size = value_object_integer(object, STR_LIT("size")),
        .notes = value_object_text(object, STR_LIT("notes")),
    };
    /* Another major version is another purchase: it never arrives as an update. */
    if (!str_equal(value_object_text(object, STR_LIT("product")), STR_LIT("asmdbg"))
        || !str_equal(value_object_text(object, STR_LIT("kind")), STR_LIT("update"))
        || !read_version(release->version, &release->number)
        || release->number.parts[0] != own_version(context).parts[0]
        || release->url.length == 0 || !is_sha256(release->sha256) || release->size <= 0) {
        error_set(error, "o aviso de atualização não é de um formato que esta versão conhece");
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------ update.json */

typedef struct {
    Str release;                /* the signed text; empty: none was published */
    int64_t checked;
    int64_t last_try;
    Str problem;
} State;

static State load_state(Arena *arena, const UpdateContext *context) {
    Str text;
    Value *object;
    Error error;
    if (!file_read_all(arena, file_join(arena, context->folder, str_from_cstr(STATE_FILE)), &text,
                       &error)
        || !json_parse(arena, text, &object, &error)) {
        return (State){ 0 };
    }
    return (State){
        .release = value_object_text(object, STR_LIT("release")),
        .checked = value_object_integer(object, STR_LIT("checked")),
        .last_try = value_object_integer(object, STR_LIT("last_try")),
        .problem = value_object_text(object, STR_LIT("problem")),
    };
}

/* `name` in the folder, with an ending no other process uses: two windows of asmdbg may be
   doing the same. */
static Str part_path(Arena *arena, Str path) {
    return str_format(arena, "%.*s.%llx.part", STR_PRINT(path),
                      (unsigned long long)clock_counter());
}

static bool save_state(Arena *arena, const UpdateContext *context, const State *state,
                       Error *error) {
    Value *object = value_new_object(arena);
    value_object_set(object, STR_LIT("release"), value_new_string(arena, state->release));
    value_object_set(object, STR_LIT("checked"), value_new_integer(arena, state->checked));
    value_object_set(object, STR_LIT("last_try"), value_new_integer(arena, state->last_try));
    value_object_set(object, STR_LIT("problem"), value_new_string(arena, state->problem));
    StrBuilder text;
    str_builder_init(&text, arena);
    json_write(&text, object, 2);

    Str path = file_join(arena, context->folder, str_from_cstr(STATE_FILE));
    Str part = part_path(arena, path);
    if (!file_make_folders(context->folder, error)
        || !file_write_all(part, str_builder_result(&text), error)) {
        return false;
    }
    if (!file_replace(part, path, error)) {
        FileProblem problem;
        (void)file_delete(part, &problem);
        return false;
    }
    return true;
}

/* The version found, when it is newer than this one. */
static bool find_newer(Arena *arena, const UpdateContext *context, Release *release) {
    State state = load_state(arena, context);
    Error error;
    Version own = own_version(context);
    return state.release.length > 0
           && read_release(arena, context, state.release, release, &error)
           && is_newer(&release->number, &own);
}

/* ------------------------------------------------------------------ the question */

static Str installer_path(Arena *arena, const UpdateContext *context, const Release *release) {
    return file_join(arena, context->folder,
                     str_format(arena, "%s%.*s.exe", INSTALLER_PREFIX, STR_PRINT(release->version)));
}

/* Deletes the installers that are no longer wanted: the one that brought this version, an
   older one, or what an interrupted download left. One in use stays. */
static void delete_old_installers(Arena *arena, const UpdateContext *context) {
    Release release;
    Str wanted = find_newer(arena, context, &release)
                     ? file_name_of(installer_path(arena, context, &release)) : (Str){ 0 };
    Vec entries = file_list_folder(arena, context->folder);
    for (size_t i = 0; i < entries.count; i++) {
        const FileEntry *entry = vec_at(&entries, i);
        if (!entry->is_folder && str_starts_with(entry->name, str_from_cstr(INSTALLER_PREFIX))
            && !str_equal(entry->name, wanted)) {
            FileProblem problem;
            (void)file_delete(file_join(arena, context->folder, entry->name), &problem);
        }
    }
}

/* The text published for this major version; empty when there is none yet. */
static bool ask_server(Arena *arena, const UpdateContext *context, Str *text, Error *error) {
    Str url = str_format(arena, "%.*s/updates/%d.txt", STR_PRINT(context->server),
                         own_version(context).parts[0]);
    int status = 0;
    if (!http_get(arena, url, str_from_cstr(USER_AGENT), SERVER_TIMEOUT_MS, &status, text, error)) {
        error_prefix(error, "sem conexão com o site do asmdbg");
        return false;
    }
    if (status == 404) {
        *text = (Str){ 0 };
        return true;
    }
    if (status != 200) {
        error_set(error, "o site do asmdbg está com problemas (HTTP %d): tente mais tarde", status);
        return false;
    }
    *text = str_trim(*text);
    Release release;
    return read_release(arena, context, *text, &release, error);
}

/* Whether `period` passed since `moment`; a moment in the future is a clock that was wrong. */
static bool has_passed(int64_t now, int64_t moment, int64_t period) {
    return now < moment || now - moment >= period;
}

bool update_check(Arena *arena, const UpdateContext *context, bool is_forced, Error *error) {
    State state = load_state(arena, context);
    if (!is_forced && (!has_passed(context->now, state.checked, CHECK_EVERY)
                       || !has_passed(context->now, state.last_try, RETRY_AFTER))) {
        delete_old_installers(arena, context);      /* the one that has just brought this version */
        return true;
    }
    Str text;
    Error answer_error = { 0 };
    bool is_answered = ask_server(arena, context, &text, &answer_error);
    if (is_answered) {
        state.release = text;
        state.checked = context->now;
    }
    state.last_try = context->now;
    state.problem = str_from_cstr(answer_error.message);
    if (!save_state(arena, context, &state, error)) {
        error_prefix(error, "gravando o aviso de atualização");
        return false;
    }
    delete_old_installers(arena, context);
    if (!is_answered) {
        *error = answer_error;
    }
    return is_answered;
}

UpdateStatus update_status(Arena *arena, const UpdateContext *context) {
    State state = load_state(arena, context);
    UpdateStatus status = { .checked = state.checked, .problem = state.problem };
    Release release;
    if (find_newer(arena, context, &release)) {
        FileStamp stamp;
        status.is_available = true;
        status.version = release.version;
        status.notes = release.notes;
        status.size = release.size;
        status.is_downloaded = file_stamp(installer_path(arena, context, &release), &stamp)
                               && stamp.size == (uint64_t)release.size;
    }
    return status;
}

/* ------------------------------------------------------------------ the installer */

static bool is_intact(Arena *arena, Str path, const Release *release) {
    Str sha256;
    Error error;
    return file_exists(path) && sha256_file(arena, path, &sha256, &error)
           && str_equal(sha256, release->sha256);
}

static bool require_newer(Arena *arena, const UpdateContext *context, Release *release,
                          Error *error) {
    if (!find_newer(arena, context, release)) {
        error_set(error, "não há atualização para instalar: esta é a versão mais nova encontrada");
        return false;
    }
    return true;
}

bool update_download(Arena *arena, const UpdateContext *context, HttpProgress *progress,
                     void *progress_context, Error *error) {
    Release release;
    if (!require_newer(arena, context, &release, error)) {
        return false;
    }
    Str path = installer_path(arena, context, &release);
    if (is_intact(arena, path, &release)) {
        return true;
    }
    Str part = part_path(arena, path);
    Str sha256;
    if (!http_download(arena, release.url, str_from_cstr(USER_AGENT), part, &sha256, progress,
                       progress_context, error)) {
        error_prefix(error, "falha ao baixar a atualização");
        return false;
    }
    FileProblem problem;
    if (!str_equal(sha256, release.sha256)) {
        (void)file_delete(part, &problem);
        error_set(error, "o arquivo baixado não é o instalador assinado pelo asmdbg e foi apagado: "
                         "tente mais tarde");
        return false;
    }
    if (!file_replace(part, path, error)) {
        (void)file_delete(part, &problem);
        return false;
    }
    return true;
}

bool update_install(Arena *arena, const UpdateContext *context, Error *error) {
    Release release;
    if (!require_newer(arena, context, &release, error)) {
        return false;
    }
    Str program = process_own_folder(arena);
    if (!file_exists(file_join(arena, program, STR_LIT("AsmdbgUI.exe")))) {
        error_set(error, "%.*s não é uma instalação do asmdbg", STR_PRINT(program));
        return false;
    }
    Str path = installer_path(arena, context, &release);
    if (!is_intact(arena, path, &release)) {
        error_set(error, "o instalador da versão %.*s não foi baixado, ou mudou depois disso: baixe "
                         "de novo", STR_PRINT(release.version));
        return false;
    }
    Str arguments[] = { STR_LIT("/update"), str_format(arena, "/D=%.*s", STR_PRINT(program)) };
    ProcessCommand command = {
        .program = path,
        .arguments = arguments,
        .argument_count = 2,
        .working_directory = context->folder,   /* not the one it is going to replace */
    };
    return process_start_detached(&command, error);
}

Value *update_status_value(Arena *arena, const UpdateContext *context, const UpdateStatus *status) {
    Value *object = value_new_object(arena);
    value_object_set(object, STR_LIT("channel"), value_new_bool(arena, true));
    value_object_set(object, STR_LIT("current"), value_new_string(arena, context->version));
    value_object_set(object, STR_LIT("available"), value_new_bool(arena, status->is_available));
    value_object_set(object, STR_LIT("version"), value_new_string(arena, status->version));
    value_object_set(object, STR_LIT("notes"), value_new_string(arena, status->notes));
    value_object_set(object, STR_LIT("size"), value_new_integer(arena, status->size));
    value_object_set(object, STR_LIT("downloaded"), value_new_bool(arena, status->is_downloaded));
    value_object_set(object, STR_LIT("checked"), value_new_integer(arena, status->checked));
    value_object_set(object, STR_LIT("problem"), value_new_string(arena, status->problem));
    return object;
}
