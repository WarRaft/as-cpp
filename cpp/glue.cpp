// A C interface to AngelScript for Rust (src/ffi.rs): an engine, what's
// registered in it (every function by the generic calling convention, its
// calls given to the host by an id), a module built of sections (its
// #includes resolved by the host), and the compiler's messages.

#include <angelscript.h>
#include "datetime/datetime.h"
#include "scriptany/scriptany.h"
#include "scriptarray/scriptarray.h"
#include "scripthandle/scripthandle.h"
#include "weakref/weakref.h"
#include "scriptbuilder/scriptbuilder.h"
#include "scriptdictionary/scriptdictionary.h"
#include "scripttable/scripttable.h"
#include "scriptmath/scriptmath.h"
#include "scriptstdstring/scriptstdstring.h"

#include <cstring>
#include <mutex>
#include <new>
#include <sstream>
#include <string>
#include <vector>

extern "C" {

int asc_ujapi_addons(asIScriptEngine *g);
int asc_handle_from_int(asIScriptEngine *g, const char *type);

// A function registered by the host called: its id, the call's arguments
// and its return.
typedef void (*asc_call_fn)(void *host, int id, asIScriptGeneric *gen);
// An #include: the host gives the section's name and text (valid until it's
// asked again), or returns a negative number when there's none.
typedef int (*asc_include_fn)(void *host, const char *include, const char *from, const char **name, const char **text, size_t *len);

struct asc_message {
    std::string section;
    int row, col;
    int type; // asEMsgType: 0 error, 1 warning, 2 information
    std::string text;
};

struct asc_engine {
    asIScriptEngine *engine;
    void *host;
    asc_call_fn call;
    asc_include_fn include;
    std::vector<asc_message> messages;
    // Globals' storage (what a registered property points at).
    std::vector<void *> blocks;
    std::vector<std::string *> strings;
    std::string error;
    // asc_predefined's text.
    std::string predefined;
};

static void on_message(const asSMessageInfo *msg, void *param) {
    asc_engine *e = (asc_engine *)param;
    e->messages.push_back(asc_message{msg->section ? msg->section : "", msg->row, msg->col, (int)msg->type, msg->message ? msg->message : ""});
}

static void on_call(asIScriptGeneric *gen) {
    asc_engine *e = (asc_engine *)gen->GetEngine()->GetUserData(1000);
    int id = (int)(size_t)gen->GetFunction()->GetUserData(1000);
    if (e && e->call) e->call(e->host, id, gen);
}

asc_engine *asc_new(void *host, asc_call_fn call, asc_include_fn include) {
    // Engines made and let go on any thread: AngelScript's thread manager
    // made once, before any (asPrepareMultithread), kept.
    static std::once_flag prepared;
    std::call_once(prepared, [] { asPrepareMultithread(); });
    asIScriptEngine *engine = asCreateScriptEngine();
    if (!engine) return nullptr;
    asc_engine *e = new asc_engine();
    e->engine = engine;
    e->host = host;
    e->call = call;
    e->include = include;
    engine->SetUserData(e, 1000);
    engine->SetMessageCallback(asFUNCTION(on_message), e, asCALL_CDECL);
    // The add-ons UjAPI has, in its order (its as.predefined's).
    RegisterStdString(engine);
    RegisterScriptAny(engine);
    RegisterScriptDateTime(engine);
    RegisterScriptHandle(engine);
    RegisterScriptWeakRef(engine);
    RegisterScriptArray(engine, true);
    RegisterStdStringUtils(engine);
    RegisterScriptDictionary(engine);
    RegisterScriptTable(engine);
    RegisterScriptMath(engine);
    asc_ujapi_addons(engine);
    return e;
}

void asc_free(asc_engine *e) {
    if (!e) return;
    e->engine->ShutDownAndRelease();
    for (void *b : e->blocks) free(b);
    for (std::string *s : e->strings) delete s;
    delete e;
}

const char *asc_options() { return asGetLibraryOptions(); }
const char *asc_version() { return asGetLibraryVersion(); }

void asc_engine_property(asc_engine *e, int property, size_t value) { e->engine->SetEngineProperty((asEEngineProp)property, (asPWORD)value); }

int asc_namespace(asc_engine *e, const char *ns) { return e->engine->SetDefaultNamespace(ns); }

// A value type of `size` bytes, plain data (a handle's id, ...).
int asc_value_type(asc_engine *e, const char *name, int size) {
    return e->engine->RegisterObjectType(name, size, asOBJ_VALUE | asOBJ_POD | asOBJ_APP_PRIMITIVE);
}

// A handle type's `T(int)` (see cpp/ujapi.cpp).
int asc_int_constructor(asc_engine *e, const char *type) { return asc_handle_from_int(e->engine, type); }

int asc_funcdef(asc_engine *e, const char *decl) { return e->engine->RegisterFuncdef(decl); }

int asc_typedef(asc_engine *e, const char *name, const char *decl) { return e->engine->RegisterTypedef(name, decl); }

int asc_function(asc_engine *e, const char *decl, int id) {
    int r = e->engine->RegisterGlobalFunction(decl, asFUNCTION(on_call), asCALL_GENERIC);
    if (r >= 0) e->engine->GetFunctionById(r)->SetUserData((void *)(size_t)id, 1000);
    return r;
}

int asc_method(asc_engine *e, const char *type, const char *decl, int id) {
    int r = e->engine->RegisterObjectMethod(type, decl, asFUNCTION(on_call), asCALL_GENERIC);
    if (r >= 0) e->engine->GetFunctionById(r)->SetUserData((void *)(size_t)id, 1000);
    return r;
}

// A global variable, its storage the engine's (zeros; a string empty).
int asc_property(asc_engine *e, const char *decl, int is_string) {
    void *p;
    if (is_string) {
        std::string *s = new std::string();
        e->strings.push_back(s);
        p = s;
    } else {
        p = calloc(1, 16);
        e->blocks.push_back(p);
    }
    return e->engine->RegisterGlobalProperty(decl, p);
}

static int on_include(const char *include, const char *from, CScriptBuilder *builder, void *param) {
    asc_engine *e = (asc_engine *)param;
    const char *name = nullptr, *text = nullptr;
    size_t len = 0;
    if (!e->include || e->include(e->host, include, from, &name, &text, &len) < 0) {
        std::string m = std::string("#include \"") + include + "\": no such file";
        e->engine->WriteMessage(from, 0, 0, asMSGTYPE_ERROR, m.c_str());
        return -1;
    }
    // (A length 0 is a C string's to the builder: an empty one given.)
    int r = builder->AddSectionFromMemory(name, len ? text : "", (unsigned)len, 0);
    return r < 0 ? r : 0;
}

struct asc_section {
    const char *name;
    const char *text;
    size_t len;
};

// A module built of `sections` (the defines given to #if): its result
// (negative: it didn't build), the messages in asc_messages.
int asc_build(asc_engine *e, const char *module, const asc_section *sections, size_t n, const char *const *defines, size_t ndefines) {
    e->messages.clear();
    CScriptBuilder b;
    b.SetIncludeCallback(on_include, e);
    int r = b.StartNewModule(e->engine, module);
    if (r < 0) return r;
    for (size_t i = 0; i < ndefines; i++) b.DefineWord(defines[i]);
    for (size_t i = 0; i < n; i++) {
        r = b.AddSectionFromMemory(sections[i].name, sections[i].len ? sections[i].text : "", (unsigned)sections[i].len, 0);
        if (r < 0) return r;
    }
    return b.BuildModule();
}

// The names of the types registered (object types, funcdefs, typedefs,
// enums), each by its index (n past the last: null).
const char *asc_type_name(asc_engine *e, size_t n) {
    asIScriptEngine *g = e->engine;
    size_t objects = g->GetObjectTypeCount(), funcdefs = g->GetFuncdefCount(), typedefs = g->GetTypedefCount(), enums = g->GetEnumCount();
    if (n < objects) return g->GetObjectTypeByIndex((asUINT)n)->GetName();
    n -= objects;
    if (n < funcdefs) return g->GetFuncdefByIndex((asUINT)n)->GetName();
    n -= funcdefs;
    if (n < typedefs) return g->GetTypedefByIndex((asUINT)n)->GetName();
    n -= typedefs;
    if (n < enums) return g->GetEnumByIndex((asUINT)n)->GetName();
    return nullptr;
}

// What's registered, as the as.predefined file the AngelScript language
// server reads (UjAPI's AngelScriptParser writes it alike: enums, classes
// with their constructors, methods, properties and funcdefs, global
// functions, global variables, typedefs; namespaces around each), so two
// engines can be held side by side. Valid till it's asked again.
const char *asc_predefined(asc_engine *e) {
    asIScriptEngine *g = e->engine;
    std::ostringstream s;
    auto open = [&](const char *ns, const char *tail) {
        if (ns && *ns) s << "namespace " << ns << " {" << tail;
    };
    auto close = [&](const char *ns, const char *tail) {
        if (ns && *ns) s << tail;
    };
    for (asUINT i = 0; i < g->GetEnumCount(); i++) {
        asITypeInfo *t = g->GetEnumByIndex(i);
        if (!t) continue;
        open(t->GetNamespace(), "\n");
        s << "enum " << t->GetName() << " {\n";
        for (asUINT j = 0; j < t->GetEnumValueCount(); j++) {
            s << "\t" << t->GetEnumValueByIndex(j, nullptr) << (j + 1 < t->GetEnumValueCount() ? "," : "") << "\n";
        }
        s << "}\n";
        close(t->GetNamespace(), "}\n");
    }
    for (asUINT i = 0; i < g->GetObjectTypeCount(); i++) {
        asITypeInfo *t = g->GetObjectTypeByIndex(i);
        if (!t) continue;
        open(t->GetNamespace(), "\n");
        s << "class " << t->GetName();
        if (t->GetSubTypeCount() > 0) {
            s << "<";
            for (asUINT k = 0; k < t->GetSubTypeCount(); k++) s << (k ? ", " : "") << t->GetSubType(k)->GetName();
            s << ">";
        }
        s << "{\n";
        for (asUINT j = 0; j < t->GetBehaviourCount(); j++) {
            asEBehaviours b;
            asIScriptFunction *f = t->GetBehaviourByIndex(j, &b);
            if (b == asBEHAVE_CONSTRUCT || b == asBEHAVE_DESTRUCT) s << "\t" << f->GetDeclaration(false, true, true) << ";\n";
        }
        for (asUINT j = 0; j < t->GetMethodCount(); j++) s << "\t" << t->GetMethodByIndex(j)->GetDeclaration(false, true, true) << ";\n";
        for (asUINT j = 0; j < t->GetPropertyCount(); j++) s << "\t" << t->GetPropertyDeclaration(j, true) << ";\n";
        for (asUINT j = 0; j < t->GetChildFuncdefCount(); j++) s << "\tfuncdef " << t->GetChildFuncdef(j)->GetFuncdefSignature()->GetDeclaration(false) << ";\n";
        s << "}\n";
        close(t->GetNamespace(), "}\n");
    }
    for (asUINT i = 0; i < g->GetGlobalFunctionCount(); i++) {
        asIScriptFunction *f = g->GetGlobalFunctionByIndex(i);
        if (!f) continue;
        open(f->GetNamespace(), " ");
        s << f->GetDeclaration(true, false, true) << ";";
        close(f->GetNamespace(), " }");
        s << "\n";
    }
    for (asUINT i = 0; i < g->GetGlobalPropertyCount(); i++) {
        const char *name, *ns;
        int type;
        if (g->GetGlobalPropertyByIndex(i, &name, &ns, &type) < 0) continue;
        open(ns, " ");
        s << g->GetTypeDeclaration(type, true) << " " << name << ";";
        close(ns, " }");
        s << "\n";
    }
    for (asUINT i = 0; i < g->GetTypedefCount(); i++) {
        asITypeInfo *t = g->GetTypedefByIndex(i);
        if (!t) continue;
        s << "typedef " << g->GetTypeDeclaration(t->GetUnderlyingTypeId()) << " " << t->GetName() << ";\n";
    }
    e->predefined = s.str();
    return e->predefined.c_str();
}

size_t asc_message_count(asc_engine *e) { return e->messages.size(); }

void asc_message_at(asc_engine *e, size_t i, const char **section, int *row, int *col, int *type, const char **text) {
    const asc_message &m = e->messages[i];
    *section = m.section.c_str();
    *row = m.row;
    *col = m.col;
    *type = m.type;
    *text = m.text.c_str();
}

// The messages written by registering (the engine's own), cleared.
void asc_clear_messages(asc_engine *e) { e->messages.clear(); }

// A generic call's return set to zeros (a function of the host that gives
// nothing back); an object returned constructed by its default.
void asc_return_default(asIScriptGeneric *gen) {
    int tid = gen->GetReturnTypeId();
    if (tid == asTYPEID_VOID) return;
    void *at = gen->GetAddressOfReturnLocation();
    asITypeInfo *t = gen->GetEngine()->GetTypeInfoById(tid);
    if (t && std::strcmp(t->GetName(), "string") == 0 && !(tid & asTYPEID_OBJHANDLE)) {
        new (at) std::string();
        return;
    }
    if (!at) return;
    // A value on the script's stack is of its type's size (a handle's 4
    // bytes): what's past it is another's.
    bool on_stack = t && !(tid & asTYPEID_OBJHANDLE) && (t->GetFlags() & asOBJ_VALUE);
    std::memset(at, 0, on_stack ? t->GetSize() : 8);
}

}
