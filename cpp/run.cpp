// A built module run by the host (src/run.rs): its globals, its functions by
// number, its threads (contexts), and what the host reads and writes of a
// native's call.

#include "run.h"

#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <vector>

// Numbers from here are of `delegates`.
static const int DELEGATES = 0x800000;

static asQWORD bits_of(void *p, size_t n) {
    asQWORD v = 0;
    if (p) std::memcpy(&v, p, n);
    return v;
}

static void handle_eq(asIScriptGeneric *g) { g->SetReturnByte(bits_of(g->GetObject(), 4) == bits_of(g->GetArgAddress(0), 4)); }
static void handle_cmp(asIScriptGeneric *g) {
    asQWORD a = bits_of(g->GetObject(), 4), b = bits_of(g->GetArgAddress(0), 4);
    g->SetReturnDWord((asDWORD)(a < b ? -1 : a > b));
}
static void handle_conv(asIScriptGeneric *g) { *(asDWORD *)g->GetAddressOfReturnLocation() = (asDWORD)bits_of(g->GetObject(), 4); }
static void handle_string(asIScriptGeneric *g) { new (g->GetAddressOfReturnLocation()) std::string(std::to_string((asDWORD)bits_of(g->GetObject(), 4))); }

static void on_line(asIScriptContext *ctx, void *param) {
    asc_thread *t = (asc_thread *)param;
    if (t->left == 0) {
        t->limit = true;
        ctx->Abort();
        return;
    }
    t->left--;
    if (t->run->line) t->run->line(t->run->host, ctx);
}

extern "C" {

// A handle type's method that needs no host: 0 opEquals, 1 opCmp, 2 its
// parent's, 3 a string.
int asc_handle_method(asIScriptEngine *g, const char *type, const char *decl, int kind) {
    asGENFUNC_t f[] = {handle_eq, handle_cmp, handle_conv, handle_string};
    return g->RegisterObjectMethod(type, decl, asFUNCTION(f[kind]), asCALL_GENERIC);
}

asc_run *asc_run_new(asIScriptEngine *g, const char *module) {
    asIScriptModule *m = g->GetModule(module);
    if (!m) return nullptr;
    return new asc_run{g, m, {}, {}, nullptr, nullptr, {}};
}

void asc_run_free(asc_run *r) {
    if (!r) return;
    for (auto *f : r->delegates) f->Release();
    for (auto *c : r->idle) c->Release();
    for (void *p : r->kept) asFreeMem(p);
    delete r;
}

void asc_run_line(asc_run *r, asc_line_fn line, void *host) {
    r->line = line;
    r->host = host;
}

// Registered globals by their index, for the host to set (null past the
// last): the name, the type's, the storage.
void *asc_global(asIScriptEngine *g, size_t i, const char **ns, const char **name, int *is_string, int *size) {
    int type;
    void *p = nullptr;
    if (i >= g->GetGlobalPropertyCount() || g->GetGlobalPropertyByIndex((asUINT)i, name, ns, &type, nullptr, nullptr, &p) < 0) return nullptr;
    asITypeInfo *t = g->GetTypeInfoById(type);
    *is_string = t && !std::strcmp(t->GetName(), "string");
    *size = t ? (int)t->GetSize() : g->GetSizeOfPrimitiveType(type);
    return p;
}

void asc_string_set(void *at, const char *text, size_t len) { ((std::string *)at)->assign(text, len); }
void asc_string_make(void *at, const char *text, size_t len) { new (at) std::string(text, len); }
const char *asc_string_get(const void *at, size_t *len) {
    *len = ((const std::string *)at)->size();
    return ((const std::string *)at)->data();
}

// A function's number (0 none): its id, a delegate's its place (the same
// method of the same object the same).
int asc_code(asc_run *r, asIScriptFunction *f) {
    if (!f) return 0;
    if (f->GetFuncType() != asFUNC_DELEGATE) return f->GetId();
    for (size_t i = 0; i < r->delegates.size(); i++) {
        asIScriptFunction *d = r->delegates[i];
        if (d == f || (d->GetDelegateObject() == f->GetDelegateObject() && d->GetDelegateFunction() == f->GetDelegateFunction())) return DELEGATES + (int)i;
    }
    f->AddRef();
    r->delegates.push_back(f);
    return DELEGATES + (int)r->delegates.size() - 1;
}

asIScriptFunction *asc_function_of(asc_run *r, int code) {
    if (code >= DELEGATES) return (size_t)(code - DELEGATES) < r->delegates.size() ? r->delegates[(size_t)(code - DELEGATES)] : nullptr;
    asIScriptFunction *f = code > 0 ? r->engine->GetFunctionById(code) : nullptr;
    return f && f->GetFuncType() == asFUNC_SCRIPT ? f : nullptr;
}

const char *asc_code_name(asc_run *r, int code) {
    asIScriptFunction *f = asc_function_of(r, code);
    if (f && f->GetFuncType() == asFUNC_DELEGATE) f = f->GetDelegateFunction();
    return f ? f->GetDeclaration(true, true, false) : nullptr;
}

// A function of the script by its name, taking nothing (0 none).
int asc_find(asc_run *r, const char *name) {
    for (asUINT i = 0; i < r->module->GetFunctionCount(); i++) {
        asIScriptFunction *f = r->module->GetFunctionByIndex(i);
        const char *ns = f->GetNamespace();
        std::string full = ns && *ns ? std::string(ns) + "::" + f->GetName() : f->GetName();
        if (f->GetParamCount() == 0 && full == name) return f->GetId();
    }
    return 0;
}

}

asIScriptContext *asc_context(asc_run *r) {
    if (!r->idle.empty()) {
        asIScriptContext *c = r->idle.back();
        r->idle.pop_back();
        return c;
    }
    return r->engine->CreateContext();
}

extern "C" {

asc_thread *asc_thread_new(asc_run *r, int code) {
    asIScriptFunction *f = asc_function_of(r, code);
    if (!f || f->GetParamCount() != 0) return nullptr;
    asc_thread *t = new asc_thread{r, asc_context(r), 0, false};
    if (!t->ctx || t->ctx->Prepare(f) < 0) {
        if (t->ctx) t->ctx->Release();
        delete t;
        return nullptr;
    }
    return t;
}

// A thread of a function given an object by its handle.
asc_thread *asc_thread_with(asc_run *r, asIScriptFunction *f, void *object) {
    if (!f) return nullptr;
    asc_thread *t = new asc_thread{r, asc_context(r), 0, false};
    if (!t->ctx || t->ctx->Prepare(f) < 0 || t->ctx->SetArgObject(0, object) < 0) {
        if (t->ctx) t->ctx->Release();
        delete t;
        return nullptr;
    }
    return t;
}

void asc_thread_free(asc_thread *t) {
    if (!t) return;
    if (t->ctx->GetState() == asEXECUTION_SUSPENDED) t->ctx->Abort();
    t->ctx->ClearLineCallback();
    t->ctx->Unprepare();
    if (t->run->idle.size() < 32) t->run->idle.push_back(t->ctx);
    else t->ctx->Release();
    delete t;
}

// Run on: 0 done, 1 suspended, 2 the limit's reached, 3 ended (aborted), 4 an
// exception. (At most `limit` statements.)
int asc_thread_run(asc_thread *t, size_t limit) {
    t->left = limit;
    t->limit = false;
    t->ctx->SetLineCallback(asFUNCTION(on_line), t, asCALL_CDECL);
    switch (t->ctx->Execute()) {
    case asEXECUTION_FINISHED: return 0;
    case asEXECUTION_SUSPENDED: return 1;
    case asEXECUTION_ABORTED: return t->limit ? 2 : 3;
    default: return 4;
    }
}

// Asked while a native of the thread runs: it stops at its next statement, or
// for good.
void asc_suspend() {
    if (asIScriptContext *c = asGetActiveContext()) c->Suspend();
}
void asc_abort() {
    if (asIScriptContext *c = asGetActiveContext()) c->Abort();
}
void asc_exception(const char *text) {
    if (asIScriptContext *c = asGetActiveContext()) c->SetException(text);
}

// What a function gave back (a bool, a number, a handle's id), 0 for nothing.
asDWORD asc_thread_return(asc_thread *t) {
    void *p = t->ctx->GetAddressOfReturnValue();
    asIScriptFunction *f = t->ctx->GetFunction(0);
    int type = f ? f->GetReturnTypeId() : asTYPEID_VOID;
    if (!p || type == asTYPEID_VOID) return 0;
    return (asDWORD)bits_of(p, type == asTYPEID_BOOL ? 1 : 4);
}

// Where a thread is, `level` calls up (false past the first).
int asc_where(asIScriptContext *ctx, unsigned level, const char **function, const char **section, int *row, int *col) {
    if (level >= ctx->GetCallstackSize()) return 0;
    asIScriptFunction *f = ctx->GetFunction(level);
    *section = nullptr;
    *row = ctx->GetLineNumber(level, col, section);
    *function = f ? f->GetDeclaration(true, true, false) : nullptr;
    return 1;
}
// A hash of where the script running now is: its functions and their places,
// the last call to the first (0: none runs).
unsigned asc_place() {
    asIScriptContext *ctx = asGetActiveContext();
    if (!ctx) return 0;
    unsigned h = 0x811C9DC5;
    auto add = [&h](const char *p, size_t n) { while (n--) h = (h ^ (unsigned char)*p++) * 0x01000193; };
    const char *function, *section;
    int row, col;
    for (unsigned level = 0; asc_where(ctx, level, &function, &section, &row, &col); level++) {
        int at[2] = {row, col};
        if (function) add(function, std::strlen(function));
        if (section) add(section, std::strlen(section));
        add((const char *)at, sizeof at);
    }
    return h;
}
asIScriptContext *asc_thread_context(asc_thread *t) { return t->ctx; }

const char *asc_exception_text(asc_thread *t, const char **function, const char **section, int *row, int *col) {
    asIScriptFunction *f = t->ctx->GetExceptionFunction();
    *section = nullptr;
    *row = t->ctx->GetExceptionLineNumber(col, section);
    *function = f ? f->GetDeclaration(true, true, false) : nullptr;
    return t->ctx->GetExceptionString();
}

// The script's globals given their first values (as asc_thread_run's).
int asc_globals(asc_run *r, size_t limit, const char **why) {
    asc_thread t{r, asc_context(r), limit, false};
    t.ctx->SetLineCallback(asFUNCTION(on_line), &t, asCALL_CDECL);
    int n = r->module->ResetGlobalVars(t.ctx);
    static thread_local std::string said;
    said = n < 0 && t.ctx->GetState() == asEXECUTION_EXCEPTION && t.ctx->GetExceptionString() ? t.ctx->GetExceptionString() : "";
    *why = said.c_str();
    t.ctx->ClearLineCallback();
    t.ctx->Unprepare();
    r->idle.push_back(t.ctx);
    return n < 0 ? (t.limit ? 2 : 4) : 0;
}

// A call's arguments: a number's bits (`size` bytes), an object's (a handle
// type's id), a string, a function.
asQWORD asc_arg_bits(asIScriptGeneric *g, unsigned i, int size) { return bits_of(g->GetAddressOfArg(i), (size_t)size); }
asDWORD asc_arg_handle(asIScriptGeneric *g, unsigned i) { return (asDWORD)bits_of(g->GetArgObject(i), 4); }
void *asc_arg_object(asIScriptGeneric *g, unsigned i) { return g->GetArgObject(i); }
const void *asc_arg_string(asIScriptGeneric *g, unsigned i) { return g->GetArgAddress(i); }
asIScriptFunction *asc_arg_function(asIScriptGeneric *g, unsigned i) { return (asIScriptFunction *)g->GetArgAddress(i); }

void asc_return_bits(asIScriptGeneric *g, asQWORD v, int size) { std::memcpy(g->GetAddressOfReturnLocation(), &v, (size_t)size); }
void asc_return_string(asIScriptGeneric *g, const char *text, size_t len) { asc_string_make(g->GetAddressOfReturnLocation(), text, len); }
// (A handle given back is held once more.)
void asc_return_function(asIScriptGeneric *g, asIScriptFunction *f) {
    if (f) f->AddRef();
    *(asIScriptFunction **)g->GetAddressOfReturnLocation() = f;
}

asIScriptEngine *asc_raw(void *e) { return *(asIScriptEngine **)e; }

}
