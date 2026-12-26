/*
 * license/license.c — see license.h. judge() decides the state from what is stored;
 * next_question() decides what the server has to be asked; the rest carries the answer back.
 */
#include "license/license.h"

#include "base/app_folder.h"
#include "base/clock.h"
#include "base/file.h"
#include "base/http.h"
#include "base/json.h"
#include "base/machine.h"
#include "license/microsoft_store.h"
#include "license/store.h"

constexpr int64_t DAY = 24 * 60 * 60;
constexpr int64_t FIRST_CHECK_DAYS = 3;
constexpr int64_t RENEW_AFTER = DAY;
constexpr int64_t RETRY_AFTER = 60 * 60;
constexpr int64_t RETRY_AFTER_BLOCKED = 60;     /* someone may be waiting for the connection */
constexpr int64_t SAVE_CLOCK_AFTER = 60 * 60;
constexpr int SERVER_TIMEOUT_MS = 10000;

static const char USER_AGENT[] = "asmdbg-license/" ASMDBG_VERSION;

static Str bytes_from_hex(Arena *arena, Str hex) {
    char *bytes = arena_alloc(arena, hex.length / 2 + 1);
    for (size_t i = 0; i + 1 < hex.length; i += 2) {
        int value = 0;
        for (size_t j = i; j < i + 2; j++) {
            char c = hex.data[j];
            value = value * 16 + (c <= '9' ? c - '0' : c - 'a' + 10);
        }
        bytes[i / 2] = (char)value;
    }
    return (Str){ bytes, hex.length / 2 };
}

bool license_context(Arena *arena, LicenseContext *context) {
    Str server = STR_LIT(ASMDBG_LICENSE_SERVER);
    Str store_id = STR_LIT(ASMDBG_STORE_ID);
    if (server.length == 0 && store_id.length == 0) {
        return false;
    }
    *context = (LicenseContext){
        .store_id = store_id,
        .server = server,
        .public_key = bytes_from_hex(arena, STR_LIT(ASMDBG_LICENSE_PUBLIC_KEY)),
        .folder = file_join(arena, app_folder(arena), STR_LIT("license")),
        .major = ASMDBG_VERSION_MAJOR,
        .now = clock_unix_time(),
    };
    return true;
}

/* ------------------------------------------------------------------ the state */

/* What is stored, with the token already read. */
typedef struct {
    LicenseStore store;
    bool has_token;
    LicenseToken token;
    Str machine;                /* empty: this computer could not be identified */
    int64_t now;                /* never before a time already seen */
} Situation;

static bool is_for_machine(const LicenseToken *token, Str machine) {
    return str_equal(token->machine, STR_LIT("*"))
           || (machine.length > 0 && str_equal(token->machine, machine));
}

static Situation look(Arena *arena, const LicenseContext *context) {
    Situation situation = { .store = license_store_load(arena, context->folder) };
    LicenseStore *store = &situation.store;
    Error error;
    if (!machine_identifier(arena, &situation.machine, &error)) {
        situation.machine = (Str){ 0 };
    }
    situation.has_token = store->token.length > 0
                          && license_token_read(arena, store->token, context->public_key,
                                                &situation.token, &error)
                          && is_for_machine(&situation.token, situation.machine);
    situation.now = context->now > store->last_seen ? context->now : store->last_seen;
    if (store->first_run == 0) {
        store->first_run = context->now;
    }
    return situation;
}

static Str date_text(Arena *arena, int64_t moment) {
    ClockTime date = clock_local_from_unix(moment);
    return str_format(arena, "%02d/%02d/%04d", date.day, date.month, date.year);
}

static void judge_license(Arena *arena, const LicenseContext *context, const Situation *situation,
                          LicenseStatus *status) {
    const LicenseToken *token = &situation->token;
    status->key = token->key;
    status->major = token->major;
    status->until = token->check_by;
    if (token->major < context->major) {
        status->state = LICENSE_OTHER_MAJOR;
        status->until = 0;
        status->message = str_format(arena, "Sua licença vitalícia vale para o asmdbg até a versão "
                                     "%lld.x, que continua funcionando. Esta é a %d.x: para usá-la "
                                     "é preciso o upgrade da licença.",
                                     (long long)token->major, context->major);
        return;
    }
    if (token->check_by == 0) {
        status->state = LICENSE_ACTIVE;
        status->message = STR_LIT("Licença vitalícia ativa. Ela não precisa mais de confirmação "
                                  "pela internet.");
        return;
    }
    if (situation->now < token->check_by) {
        status->state = LICENSE_ACTIVE;
        status->message = str_format(arena, "Licença vitalícia ativa neste computador. A confirmação "
                                     "pela internet é automática; sem conexão, o asmdbg funciona "
                                     "até %.*s.", STR_PRINT(date_text(arena, token->check_by)));
        return;
    }
    status->state = LICENSE_CHECK_NEEDED;
    status->message = str_format(arena, "Sua licença é vitalícia e continua sua. Falta só confirmar "
                                 "este computador: a última confirmação foi em %.*s. Conecte à "
                                 "internet e tudo volta a funcionar. Até lá, dá para abrir, editar "
                                 "e salvar.",
                                 STR_PRINT(date_text(arena, token->issued)));
}

void license_judge_trial(Arena *arena, int64_t expires, int64_t now, LicenseStatus *status) {
    status->until = expires;
    if (now >= expires) {
        status->state = LICENSE_TRIAL_ENDED;
        status->message = str_format(arena, "A avaliação terminou em %.*s. Para continuar usando o "
                                     "asmdbg, ative uma licença.",
                                     STR_PRINT(date_text(arena, expires)));
        return;
    }
    int64_t days = (expires - now + DAY - 1) / DAY;
    status->state = LICENSE_TRIAL;
    status->message = str_format(arena, "Avaliação com tudo liberado: %s %lld dia%s (até %.*s).",
                                 days == 1 ? "falta" : "faltam", (long long)days,
                                 days == 1 ? "" : "s", STR_PRINT(date_text(arena, status->until)));
}

static void judge_without_token(Arena *arena, const Situation *situation, LicenseStatus *status) {
    if (situation->store.is_refused) {
        status->state = LICENSE_REFUSED;
        status->message = STR_LIT("O servidor não aceita mais esta chave neste computador: a licença "
                                  "foi desativada aqui ou cancelada. Ative de novo com a sua chave.");
        return;
    }
    status->until = situation->store.first_run + FIRST_CHECK_DAYS * DAY;
    if (situation->now >= status->until) {
        status->state = LICENSE_FIRST_CHECK_NEEDED;
        status->message = STR_LIT("O asmdbg ainda não conseguiu falar com o servidor de licenças. "
                                  "Conecte à internet para começar a avaliação ou validar a sua "
                                  "licença.");
        return;
    }
    status->state = LICENSE_NOT_CHECKED;
    status->message = str_format(arena, "Tudo liberado até %.*s. Antes disso, conecte à internet uma "
                                 "vez para começar a avaliação ou validar a sua licença.",
                                 STR_PRINT(date_text(arena, status->until)));
}

void license_set_permissions(LicenseStatus *status) {
    status->is_allowed = status->state == LICENSE_ACTIVE || status->state == LICENSE_TRIAL
                         || status->state == LICENSE_NOT_CHECKED;
    status->is_editing_allowed = status->is_allowed || status->state == LICENSE_CHECK_NEEDED;
}

static LicenseStatus judge(Arena *arena, const LicenseContext *context, const Situation *situation) {
    LicenseStatus status = {
        .key = situation->store.key,
        .is_key_waiting = situation->store.is_key_waiting,
        .problem = situation->store.problem,
    };
    if (!situation->has_token) {
        judge_without_token(arena, situation, &status);
    } else if (situation->token.kind == LICENSE_TOKEN_TRIAL) {
        license_judge_trial(arena, situation->token.expires, situation->now, &status);
    } else {
        judge_license(arena, context, situation, &status);
    }
    license_set_permissions(&status);
    return status;
}

LicenseStatus license_status(Arena *arena, const LicenseContext *context) {
    if (context->store_id.length > 0) {
        return microsoft_store_status(arena, context->now);
    }
    Situation situation = look(arena, context);
    LicenseStore *store = &situation.store;
    if (context->now > store->last_seen + SAVE_CLOCK_AFTER) {
        /* Failing to note the time changes nothing for the user. */
        store->last_seen = context->now;
        Error error;
        (void)license_store_save(arena, context->folder, store, &error);
    }
    return judge(arena, context, &situation);
}

/* ------------------------------------------------------------------ asking the server */

typedef enum : uint8_t {
    QUESTION_NONE,
    QUESTION_ACTIVATE,
    QUESTION_RENEW,
    QUESTION_TRIAL,
    QUESTION_DEACTIVATE,
} Question;

static const char *question_path(Question question) {
    switch (question) {
    case QUESTION_ACTIVATE:
        return "activate";
    case QUESTION_RENEW:
        return "renew";
    case QUESTION_TRIAL:
        return "trial";
    case QUESTION_DEACTIVATE:
        return "deactivate";
    case QUESTION_NONE:
        break;
    }
    return "";
}

static Question next_question(const LicenseContext *context, const Situation *situation,
                              bool is_forced) {
    const LicenseStore *store = &situation->store;
    if (store->is_key_waiting || (store->is_refused && is_forced)) {
        return QUESTION_ACTIVATE;
    }
    if (!situation->has_token) {
        return store->is_refused ? QUESTION_NONE : QUESTION_TRIAL;
    }
    const LicenseToken *token = &situation->token;
    if (token->kind == LICENSE_TOKEN_TRIAL) {
        /* Its dates do not change; asking again only corrects a clock that ran ahead. */
        return is_forced ? QUESTION_TRIAL : QUESTION_NONE;
    }
    if (token->check_by == 0) {
        return QUESTION_NONE;
    }
    bool is_due = situation->now >= token->issued + RENEW_AFTER || token->major < context->major;
    return is_due || is_forced ? QUESTION_RENEW : QUESTION_NONE;
}

typedef enum : uint8_t {
    ANSWER_NONE,                /* no connection, or the server is in trouble */
    ANSWER_DENIED,              /* the server said no */
    ANSWER_GIVEN,
} AnswerKind;

typedef struct {
    AnswerKind kind;
    Str code;                   /* ANSWER_DENIED: the server's reason */
    Str token;                  /* ANSWER_GIVEN: as text */
    LicenseToken read;
} Answer;

static Str member_text(const Value *object, const char *name) {
    const Value *value = object->kind == VALUE_OBJECT
                             ? value_object_get(object, str_from_cstr(name)) : nullptr;
    return value != nullptr && value->kind == VALUE_STRING ? value->string : (Str){ 0 };
}

/* The reasons the user can do something about; the server's own text covers the others. */
static void set_denial(Error *error, Str code, Str message) {
    if (str_equal(code, STR_LIT("unknown_key"))) {
        error_set(error, "chave não encontrada: confira o que foi digitado");
    } else if (str_equal(code, STR_LIT("machine_limit"))) {
        error_set(error, "esta chave já está em uso no número máximo de computadores: desative um "
                         "deles (menu, Licença) ou fale com o suporte");
    } else if (str_equal(code, STR_LIT("revoked"))) {
        error_set(error, "esta licença foi cancelada: fale com o suporte");
    } else if (str_equal(code, STR_LIT("machine_released"))) {
        error_set(error, "a licença foi desativada neste computador");
    } else {
        error_set(error, "o servidor de licenças recusou: %.*s",
                  STR_PRINT(message.length > 0 ? message : code));
    }
}

/* Asks and checks the answer: signed, for this question, for this computer. */
static Answer ask_server(Arena *arena, const LicenseContext *context, Question question, Str key,
                         Str machine, Error *error) {
    Answer answer = { 0 };
    Str nonce = machine_random_hex(arena, 16);
    Value *request = value_new_object(arena);
    value_object_set(request, STR_LIT("product"), value_new_string(arena, STR_LIT("asmdbg")));
    value_object_set(request, STR_LIT("version"), value_new_string(arena, STR_LIT(ASMDBG_VERSION)));
    value_object_set(request, STR_LIT("major"), value_new_integer(arena, context->major));
    value_object_set(request, STR_LIT("machine"), value_new_string(arena, machine));
    value_object_set(request, STR_LIT("nonce"), value_new_string(arena, nonce));
    if (question != QUESTION_TRIAL) {
        value_object_set(request, STR_LIT("key"), value_new_string(arena, key));
    }
    StrBuilder body;
    str_builder_init(&body, arena);
    json_write(&body, request, 0);

    Str url = str_format(arena, "%.*s/v1/%s", STR_PRINT(context->server), question_path(question));
    int http_status = 0;
    Str text;
    if (!http_post_json(arena, url, str_from_cstr(USER_AGENT), str_builder_result(&body),
                        SERVER_TIMEOUT_MS, &http_status, &text, error)) {
        error_prefix(error, "sem conexão com o servidor de licenças");
        return answer;
    }
    Value *object;
    Error parse_error;
    bool is_json = json_parse(arena, text, &object, &parse_error);
    Str code = is_json ? member_text(object, "error") : (Str){ 0 };
    if (http_status == 403 && code.length > 0) {
        set_denial(error, code, member_text(object, "message"));
        answer.kind = ANSWER_DENIED;
        answer.code = code;
        return answer;
    }
    if (http_status != 200 || !is_json) {
        error_set(error, "o servidor de licenças está com problemas (HTTP %d): tente mais tarde",
                  http_status);
        return answer;
    }
    if (question == QUESTION_DEACTIVATE) {
        answer.kind = ANSWER_GIVEN;
        return answer;
    }

    answer.token = member_text(object, "license");
    if (!license_token_read(arena, answer.token, context->public_key, &answer.read, error)) {
        return answer;
    }
    LicenseTokenKind expected = question == QUESTION_TRIAL ? LICENSE_TOKEN_TRIAL
                                                           : LICENSE_TOKEN_LICENSE;
    if (answer.read.kind != expected || !str_equal(answer.read.nonce, nonce)
        || !is_for_machine(&answer.read, machine)) {
        error_set(error, "a resposta do servidor de licenças não é a deste pedido");
        return answer;
    }
    answer.kind = ANSWER_GIVEN;
    return answer;
}

/* Puts the answer in what is stored. */
static void apply_answer(LicenseStore *store, Question question, const Situation *asked,
                         const Answer *answer) {
    if (answer->kind == ANSWER_GIVEN) {
        store->token = answer->token;
        /* The server's clock wins over one that was ahead when asmdbg looked at it. */
        store->last_seen = answer->read.issued;
        store->is_refused = false;
        if (question != QUESTION_TRIAL) {
            store->key = (Str){ 0 };
            store->is_key_waiting = false;
        }
    } else if (answer->kind == ANSWER_DENIED && question == QUESTION_ACTIVATE) {
        store->is_key_waiting = false;
        store->key = store->is_refused ? store->key : (Str){ 0 };
    } else if (answer->kind == ANSWER_DENIED && question == QUESTION_RENEW
               && (str_equal(answer->code, STR_LIT("revoked"))
                   || str_equal(answer->code, STR_LIT("machine_released"))
                   || str_equal(answer->code, STR_LIT("unknown_key")))) {
        store->token = (Str){ 0 };
        store->key = asked->token.key;
        store->is_refused = true;
    }
}

/* Whether another process changed the license while the server was being asked. */
static bool has_changed(const LicenseStore *before, const LicenseStore *after) {
    return !str_equal(before->token, after->token) || !str_equal(before->key, after->key)
           || before->is_key_waiting != after->is_key_waiting
           || before->is_refused != after->is_refused;
}

static bool ask_and_store(Arena *arena, const LicenseContext *context, Question question,
                          const Situation *situation, Error *error) {
    if (situation->machine.length == 0) {
        Str machine;
        return machine_identifier(arena, &machine, error);
    }
    Str key = question == QUESTION_RENEW ? situation->token.key : situation->store.key;
    Error answer_error = { 0 };
    Answer answer = ask_server(arena, context, question, key, situation->machine, &answer_error);

    LicenseStore current = license_store_load(arena, context->folder);
    if (has_changed(&situation->store, &current)) {
        return true;
    }
    current.first_run = situation->store.first_run;
    apply_answer(&current, question, situation, &answer);
    current.last_try = context->now;
    current.problem = str_from_cstr(answer_error.message);
    if (!license_store_save(arena, context->folder, &current, error)) {
        error_prefix(error, "gravando a licença");
        return false;
    }
    if (answer.kind != ANSWER_GIVEN) {
        *error = answer_error;
        return false;
    }
    return true;
}

bool license_refresh(Arena *arena, const LicenseContext *context, bool is_forced, Error *error) {
    if (context->store_id.length > 0) {
        microsoft_store_refresh(context->now);
        return true;
    }
    Situation situation = look(arena, context);
    Question question = next_question(context, &situation, is_forced);
    if (question == QUESTION_NONE) {
        return true;
    }
    int64_t since_last_try = context->now - situation.store.last_try;
    int64_t wait = judge(arena, context, &situation).is_allowed ? RETRY_AFTER : RETRY_AFTER_BLOCKED;
    if (!is_forced && since_last_try >= 0 && since_last_try < wait) {
        return true;
    }
    if (ask_and_store(arena, context, question, &situation, error)) {
        return true;
    }
    /* A key the server refused must not keep the trial from starting. */
    Situation after = look(arena, context);
    if (question == QUESTION_ACTIVATE && !after.store.is_key_waiting
        && next_question(context, &after, false) == QUESTION_TRIAL) {
        Error trial_error;
        (void)ask_and_store(arena, context, QUESTION_TRIAL, &after, &trial_error);
    }
    return false;
}

/* The commands about keys mean nothing in the copy of the Store. */
static bool is_store_copy(const LicenseContext *context, Error *error) {
    if (context->store_id.length == 0) {
        return false;
    }
    error_set(error, "na Microsoft Store a licença é da sua conta Microsoft: não há chave nem "
                     "arquivo de licença");
    return true;
}

/* Keys are typed by hand or pasted from an e-mail: spaces and case do not matter. */
static Str clean_key(Arena *arena, Str typed) {
    StrBuilder key;
    str_builder_init(&key, arena);
    Str upper = str_upper(arena, typed);
    for (size_t i = 0; i < upper.length; i++) {
        if (!str_is_space(upper.data[i])) {
            str_builder_append_char(&key, upper.data[i]);
        }
    }
    return str_builder_result(&key);
}

bool license_activate(Arena *arena, const LicenseContext *context, Str key, Error *error) {
    if (is_store_copy(context, error)) {
        return false;
    }
    Situation situation = look(arena, context);
    Str cleaned = clean_key(arena, key);
    if (cleaned.length == 0) {
        error_set(error, "digite a chave da licença");
        return false;
    }
    LicenseStore store = situation.store;
    store.key = cleaned;
    store.is_key_waiting = true;
    if (!license_store_save(arena, context->folder, &store, error)) {
        return false;
    }
    if (license_refresh(arena, context, true, error)) {
        return true;
    }
    if (license_store_load(arena, context->folder).is_key_waiting) {
        error_prefix(error, "a chave foi guardada e será ativada quando houver conexão");
    }
    return false;
}

bool license_deactivate(Arena *arena, const LicenseContext *context, Error *error) {
    if (is_store_copy(context, error)) {
        return false;
    }
    Situation situation = look(arena, context);
    if (!situation.has_token || situation.token.kind != LICENSE_TOKEN_LICENSE) {
        error_set(error, "não há licença ativa neste computador");
        return false;
    }
    if (situation.token.check_by == 0) {
        error_set(error, "esta licença é permanente e não ocupa vaga no servidor");
        return false;
    }
    Answer answer = ask_server(arena, context, QUESTION_DEACTIVATE, situation.token.key,
                               situation.machine, error);
    bool is_released = answer.kind == ANSWER_GIVEN
                       || (answer.kind == ANSWER_DENIED
                           && str_equal(answer.code, STR_LIT("machine_released")));
    if (!is_released) {
        return false;
    }
    LicenseStore store = situation.store;
    store.token = (Str){ 0 };
    store.key = (Str){ 0 };
    store.is_key_waiting = false;
    store.problem = (Str){ 0 };
    store.last_try = 0;
    return license_store_save(arena, context->folder, &store, error);
}

bool license_import(Arena *arena, const LicenseContext *context, Str path, Error *error) {
    if (is_store_copy(context, error)) {
        return false;
    }
    Str text;
    if (!file_read_all(arena, path, &text, error)) {
        return false;
    }
    Situation situation = look(arena, context);
    LicenseToken token;
    if (!license_token_read(arena, str_trim(text), context->public_key, &token, error)) {
        return false;
    }
    if (token.kind != LICENSE_TOKEN_LICENSE || !is_for_machine(&token, situation.machine)) {
        error_set(error, "este arquivo de licença é de outro computador");
        return false;
    }
    LicenseStore store = situation.store;
    store.token = str_trim(text);
    store.key = (Str){ 0 };
    store.is_key_waiting = false;
    store.is_refused = false;
    store.problem = (Str){ 0 };
    return license_store_save(arena, context->folder, &store, error);
}

bool license_require(Arena *arena, Error *error) {
    LicenseContext context;
    if (!license_context(arena, &context)) {
        return true;
    }
    LicenseStatus status = license_status(arena, &context);
    bool is_final = status.state == LICENSE_ACTIVE || status.state == LICENSE_TRIAL
                    || context.store_id.length > 0;     /* Windows was just asked */
    if (!is_final) {
        Error refresh_error;
        (void)license_refresh(arena, &context, false, &refresh_error);
        status = license_status(arena, &context);
    }
    if (!status.is_allowed) {
        error_set(error, "%.*s", STR_PRINT(status.message));
    }
    return status.is_allowed;
}

/* ------------------------------------------------------------------ for the UI */

static const char *state_name(LicenseState state) {
    switch (state) {
    case LICENSE_ACTIVE:
        return "active";
    case LICENSE_TRIAL:
        return "trial";
    case LICENSE_NOT_CHECKED:
        return "not_checked";
    case LICENSE_TRIAL_ENDED:
        return "trial_ended";
    case LICENSE_CHECK_NEEDED:
        return "check_needed";
    case LICENSE_FIRST_CHECK_NEEDED:
        return "first_check_needed";
    case LICENSE_OTHER_MAJOR:
        return "other_major";
    case LICENSE_REFUSED:
        return "refused";
    }
    return "";
}

Value *license_status_value(Arena *arena, const LicenseContext *context,
                            const LicenseStatus *status) {
    constexpr size_t SHOWN = 4;
    Str key = status->key;
    if (key.length > SHOWN) {
        key = str_format(arena, "…%.*s", STR_PRINT(str_slice(key, key.length - SHOWN, key.length)));
    }
    Value *object = value_new_object(arena);
    value_object_set(object, STR_LIT("required"), value_new_bool(arena, true));
    value_object_set(object, STR_LIT("allowed"), value_new_bool(arena, status->is_allowed));
    value_object_set(object, STR_LIT("editing"), value_new_bool(arena, status->is_editing_allowed));
    value_object_set(object, STR_LIT("store_id"), value_new_string(arena, context->store_id));
    value_object_set(object, STR_LIT("state"),
                     value_new_string(arena, str_from_cstr(state_name(status->state))));
    value_object_set(object, STR_LIT("message"), value_new_string(arena, status->message));
    value_object_set(object, STR_LIT("problem"), value_new_string(arena, status->problem));
    value_object_set(object, STR_LIT("key"), value_new_string(arena, key));
    value_object_set(object, STR_LIT("waiting"), value_new_bool(arena, status->is_key_waiting));
    value_object_set(object, STR_LIT("until"), value_new_integer(arena, status->until));
    value_object_set(object, STR_LIT("major"), value_new_integer(arena, status->major));
    return object;
}
