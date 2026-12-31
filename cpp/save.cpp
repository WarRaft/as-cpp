// A script's state written and made again (a saved game): its globals, every
// object they, the threads and the handles given to the game reach, and the
// threads asleep, their calls and variables. Read by the same script built by
// the same library (a check of both is first): places in its bytecode are.
//
// By the library's own API (reflection, contexts' serialization). What isn't
// in it, each looked at again when the library is updated (tests/run.rs, `saved`):
// a module's global's storage (`globals_of`), an array's and a grid's buffer
// (`Buffer`), the values of a dictionary (`Peek`).

#include "run.h"

#include "datetime/datetime.h"
#include "scriptany/scriptany.h"
#include "scriptarray/scriptarray.h"
#include "scriptdictionary/scriptdictionary.h"
#include "scriptgrid/scriptgrid.h"
#include "scripthandle/scripthandle.h"
#include "scripttable/scripttable.h"
#include "weakref/weakref.h"
#include "../angelscript/source/as_module.h"

#include <cstring>
#include <map>
#include <new>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

typedef std::runtime_error Fail;

// asCModule::m_scriptGlobals (protected): by the one way C++ lets a private
// member's name be given, a template's argument.
typedef asCSymbolTable<asCGlobalProperty> asCModule::*Globals;
Globals globals_of();
// CScriptGrid::buffer: elements put in with no constructor of theirs run.
typedef AS_NAMESPACE_QUALIFIER SGridBuffer *CScriptGrid::*Cells;
Cells cells_of();
template <Globals G, Cells C> struct Reach {
    friend Globals globals_of() { return G; }
    friend Cells cells_of() { return C; }
};
template struct Reach<&asCModule::m_scriptGlobals, &CScriptGrid::buffer>;

// An array's buffer (scriptarray.cpp's SArrayBuffer: room, count, elements);
// a grid's is as it (SGridBuffer: width, height, elements).
struct Buffer {
    asDWORD room, count;
    asBYTE data[1];
};
// A dictionary's value from inside.
template <typename V> struct Peek : V {
    static void *&object(V *v) { return static_cast<Peek *>(v)->m_valueObj; }
    static asINT64 &number(V *v) { return static_cast<Peek *>(v)->m_valueInt; }
    static int &type(V *v) { return static_cast<Peek *>(v)->m_typeId; }
    static void engine(V *v, asIScriptEngine *e) { static_cast<Peek *>(v)->m_engine = e; }
};

const int HANDLE = asTYPEID_OBJHANDLE | asTYPEID_HANDLETOCONST;

bool is_object(int type) { return (type & asTYPEID_MASK_OBJECT) != 0; }

struct Types {
    asIScriptEngine *g;
    asITypeInfo *info(int type) const { return g->GetTypeInfoById(type & ~HANDLE); }
    bool function(int type) const {
        asITypeInfo *t = is_object(type) ? info(type) : nullptr;
        return t && t->GetFuncdefSignature();
    }
    // An object by its handle's or its own type, held by count.
    bool counted(int type) const {
        asITypeInfo *t = is_object(type) ? info(type) : nullptr;
        return t && (t->GetFlags() & asOBJ_REF);
    }
};

// Where a value is: at `at`, or by the pointer there.
struct Slot {
    void *at;
    bool pointer;
};

// A place a reference points at.
enum Place { NOWHERE, VARIABLE, OBJECT, GLOBAL, CONSTANT, MEMBER, ELEMENT, COPY, NUMBER };

// A function's variables that hold something now: one for each place in its
// frame (a name before a temporary's).
std::vector<asUINT> variables(asIScriptContext *c, asUINT level) {
    std::map<int, asUINT> at;
    int n = c->GetVarCount(level);
    for (int v = 0; v < n; v++) {
        if (!c->IsVarInScope(v, level)) continue;
        const char *name = nullptr;
        int offset = 0;
        c->GetVar(v, level, &name, nullptr, nullptr, nullptr, &offset);
        auto i = at.find(offset);
        if (i == at.end() || (name && *name)) at[offset] = (asUINT)v;
    }
    std::vector<asUINT> out;
    for (auto &p : at) out.push_back(p.second);
    return out;
}

// A frame's base: its variable's place less its offset (null: it has none).
asDWORD *frame(asIScriptContext *c, asUINT level) {
    if (c->GetVarCount(level) <= 0) return nullptr;
    int offset = 0;
    c->GetVar(0, level, nullptr, nullptr, nullptr, nullptr, &offset);
    asDWORD *p = (asDWORD *)c->GetAddressOfVar(0, level, true, true);
    return p ? p + offset : nullptr;
}

// Whether a function gives an object back where its caller tells it to.
bool returns_there(const Types &t, asIScriptFunction *f) {
    asDWORD flags = 0;
    int type = f->GetReturnTypeId(&flags);
    asITypeInfo *i = is_object(type) && !(type & asTYPEID_OBJHANDLE) && !(flags & asTM_INOUTREF) ? t.info(type) : nullptr;
    return i && (i->GetFlags() & asOBJ_VALUE);
}

struct Bytes {
    std::string b;
    void raw(const void *p, size_t n) { b.append((const char *)p, n); }
    void n(asQWORD v) {
        // (7 bits a byte.)
        while (v > 127) {
            b.push_back((char)(v | 128));
            v >>= 7;
        }
        b.push_back((char)v);
    }
    void s(const std::string &t) {
        n(t.size());
        b += t;
    }
};

struct Reader {
    const char *p, *end;
    void raw(void *to, size_t n) {
        if ((size_t)(end - p) < n) throw Fail("it ends too early");
        std::memcpy(to, p, n);
        p += n;
    }
    asQWORD n() {
        asQWORD v = 0;
        for (int k = 0; k < 64; k += 7) {
            asBYTE x;
            raw(&x, 1);
            v |= (asQWORD)(x & 127) << k;
            if (x < 128) return v;
        }
        throw Fail("a number too long");
    }
    // How many of something, each at least a byte.
    size_t count() {
        asQWORD v = n();
        if (v > (asQWORD)(end - p)) throw Fail("more than there is");
        return (size_t)v;
    }
    std::string s() {
        std::string t(count(), 0);
        raw(&t[0], t.size());
        return t;
    }
};

// A function known again: where it is in the module's build, and that it's it.
std::string signature(asIScriptFunction *f) {
    asUINT n = 0;
    f->GetByteCode(&n);
    return std::string(f->GetDeclaration(true, true, false)) + " " + std::to_string(n);
}

struct Object {
    void *at;
    // Its type; 0 a delegate's.
    int type;
    // The object it's a member of (by value: made with it) and which, from 1.
    size_t owner;
    asUINT member;
};

struct Writer {
    asc_run *run;
    Types t;
    Bytes types, objects, roots;
    std::vector<int> type_list;
    std::map<int, size_t> type_at;
    std::vector<Object> list;
    std::unordered_map<void *, size_t> known;
    // References, told once every object is known.
    struct Ref {
        size_t thread;
        asUINT level;
        // 0 a variable, 1 where it returns, 2 pushed for a call.
        int kind;
        asUINT index;
        void *to;
        int type;
    };
    std::vector<Ref> refs;
    std::vector<asIScriptContext *> contexts;

    explicit Writer(asc_run *r) : run(r), t{r->engine} {}

    void type(Bytes &o, int id) {
        auto i = type_at.find(id);
        if (i == type_at.end()) {
            i = type_at.emplace(id, type_list.size()).first;
            type_list.push_back(id);
        }
        o.n(i->second);
    }

    // An object's number from 1 (0 none), written later if it's new.
    size_t number(void *p, int type) {
        if (!p) return 0;
        auto i = known.find(p);
        if (i != known.end()) return i->second;
        if (type) {
            asITypeInfo *i = t.info(type);
            if (i->GetFlags() & asOBJ_SCRIPT_OBJECT) type = ((asIScriptObject *)p)->GetTypeId();
            else type &= ~HANDLE;
        }
        list.push_back({p, type, 0, 0});
        known.emplace(p, list.size());
        return list.size();
    }

    void function(Bytes &o, asIScriptFunction *f) {
        if (!f) return o.n(0);
        if (f->GetFuncType() == asFUNC_DELEGATE) {
            o.n(1);
            return o.n(number(f, 0));
        }
        if (f->GetFuncType() == asFUNC_SYSTEM) {
            o.n(3);
            return o.n(f->GetId());
        }
        o.n(2);
        o.n(f->GetId());
        o.s(signature(f));
    }

    // The value at `p` (an object's: the object).
    void value(Bytes &o, void *p, int type) {
        if (type == asTYPEID_VOID) return;
        if (!is_object(type)) return o.raw(p, t.g->GetSizeOfPrimitiveType(type));
        if (t.function(type)) return function(o, *(asIScriptFunction **)p);
        if (type & asTYPEID_OBJHANDLE) return o.n(number(*(void **)p, type));
        asITypeInfo *i = t.info(type);
        if (i->GetFlags() & asOBJ_REF) return o.n(number(p, type));
        std::string name = i->GetName();
        if (name == "string") return o.s(*(std::string *)p);
        if (name == "dictionaryValue") return dictionary_value(o, (CScriptDictValue *)p);
        if (name == "tableValue") return dictionary_value(o, (CScriptTableValue *)p);
        if (name == "weakref" || name == "const_weakref") {
            asITypeInfo *of = i->GetSubType();
            void *obj = ((CScriptWeakRef *)p)->Get();
            o.n(number(obj, of->GetTypeId()));
            if (obj) t.g->ReleaseScriptObject(obj, of);
            return;
        }
        if (name == "ref") {
            CScriptHandle *h = (CScriptHandle *)p;
            asITypeInfo *of = h->GetType();
            if (of && of->GetFuncdefSignature()) throw Fail("a ref to a function");
            return o.n(of ? number(h->GetRef(), of->GetTypeId()) : 0);
        }
        if ((i->GetFlags() & asOBJ_POD) || name == "datetime") return o.raw(p, i->GetSize());
        throw Fail("a value of type " + name);
    }

    template <typename V> void dictionary_value(Bytes &o, V *v) {
        int id = Peek<V>::type(v);
        o.n(id == 0 ? 0 : 1);
        if (id == 0) return;
        type(o, id);
        if (!is_object(id)) {
            // (What's past its size is what the memory had.)
            asQWORD x = 0;
            std::memcpy(&x, &Peek<V>::number(v), t.g->GetSizeOfPrimitiveType(id));
            return o.raw(&x, 8);
        }
        value(o, id & asTYPEID_OBJHANDLE ? (void *)&Peek<V>::object(v) : Peek<V>::object(v), id);
    }

    void object(Bytes &o, const Object &x) {
        if (!x.type) {
            asIScriptFunction *f = (asIScriptFunction *)x.at;
            function(o, f->GetDelegateFunction());
            return o.n(number(f->GetDelegateObject(), f->GetDelegateObjectType()->GetTypeId()));
        }
        asITypeInfo *i = t.info(x.type);
        if (i->GetFlags() & asOBJ_SCRIPT_OBJECT) {
            asIScriptObject *s = (asIScriptObject *)x.at;
            size_t self = known.at(x.at);
            for (asUINT p = 0; p < s->GetPropertyCount(); p++) {
                int id = s->GetPropertyTypeId(p);
                void *at = s->GetAddressOfProperty(p);
                value(o, at, id);
                if (!is_object(id) || (id & asTYPEID_OBJHANDLE) || !(t.info(id)->GetFlags() & asOBJ_SCRIPT_OBJECT)) continue;
                Object &m = list[number(at, id) - 1];
                m.owner = self;
                m.member = p;
            }
            return;
        }
        std::string name = i->GetName();
        if (name == "array") {
            CScriptArray *a = (CScriptArray *)x.at;
            for (asUINT k = 0; k < a->GetSize(); k++) value(o, a->At(k), a->GetElementTypeId());
        } else if (name == "grid") {
            CScriptGrid *a = (CScriptGrid *)x.at;
            for (asUINT h = 0; h < a->GetHeight(); h++)
                for (asUINT w = 0; w < a->GetWidth(); w++) value(o, a->At(w, h), a->GetElementTypeId());
        } else if (name == "dictionary") {
            CScriptDictionary *d = (CScriptDictionary *)x.at;
            o.n(d->GetSize());
            for (auto k = d->begin(); k != d->end(); ++k) {
                o.s(k.GetKey());
                dictionary_value(o, (*d)[k.GetKey()]);
            }
        } else if (name == "table") {
            CScriptTable *d = (CScriptTable *)x.at;
            o.n(d->GetSize());
            for (auto k = d->begin(); k != d->end(); ++k) {
                o.n(k.GetKey());
                dictionary_value(o, (*d)[k.GetKey()]);
            }
        } else if (name == "any") {
            CScriptAny *a = (CScriptAny *)x.at;
            int id = a->GetTypeId();
            o.n(id == 0 ? 0 : 1);
            if (!id) return;
            type(o, id);
            if (id & asTYPEID_OBJHANDLE) {
                void *h = nullptr;
                a->Retrieve(&h, id);
                value(o, &h, id);
                if (h) t.g->ReleaseScriptObject(h, t.info(id));
            } else if (is_object(id)) {
                throw Fail("an any with an object by value");
            } else {
                asQWORD v = 0;
                a->Retrieve(&v, id);
                o.raw(&v, 8);
            }
        } else {
            throw Fail("an object of type " + name);
        }
    }

    // What an object is made with.
    void shape(Bytes &o, const Object &x) {
        o.n(x.type ? 1 : 0);
        if (!x.type) return;
        type(o, x.type);
        o.n(x.owner);
        if (x.owner) return o.n(x.member);
        std::string name = t.info(x.type)->GetName();
        if (t.info(x.type)->GetFlags() & asOBJ_SCRIPT_OBJECT) return;
        if (name == "array") o.n(((CScriptArray *)x.at)->GetSize());
        if (name == "grid") {
            o.n(((CScriptGrid *)x.at)->GetWidth());
            o.n(((CScriptGrid *)x.at)->GetHeight());
        }
    }

    void thread(asc_thread *th) {
        Bytes &o = roots;
        asIScriptContext *c = th->ctx;
        size_t number_of = contexts.size();
        contexts.push_back(c);
        // Not begun: its function and the object it's given, if any.
        if (c->GetState() == asEXECUTION_PREPARED) {
            asIScriptFunction *f = c->GetFunction(0);
            o.n(0);
            function(o, f);
            int id = 0;
            if (f->GetParamCount()) f->GetParam(0, &id);
            o.n(id ? 1 : 0);
            if (id) {
                type(o, id);
                value(o, c->GetAddressOfArg(0), id);
            }
            return;
        }
        asUINT depth = c->GetCallstackSize();
        if (c->GetState() != asEXECUTION_SUSPENDED || !depth) throw Fail("a thread that isn't asleep");
        o.n(depth);
        for (asUINT n = depth; n-- > 0;) {
            asDWORD r[4];
            asIScriptFunction *f = nullptr;
            if (c->GetCallStateRegisters(n, &r[0], &f, &r[1], &r[2], &r[3]) != asSUCCESS) throw Fail("a thread asleep in a function a sort calls");
            function(o, f);
            o.raw(r, sizeof r);
            o.n(f->GetObjectType() ? number(c->GetThisPointer(n), c->GetThisTypeId(n)) : 0);
        }
        asIScriptFunction *system = nullptr, *first = nullptr;
        asDWORD sp = 0, args = 0;
        asQWORD v = 0;
        void *held = nullptr;
        c->GetStateRegisters(0, &system, &first, &sp, &args, &v, &held, nullptr);
        if (system || held) throw Fail("a thread asleep in the middle of a call");
        function(o, first);
        o.raw(&sp, 4);
        o.raw(&args, 4);
        o.raw(&v, 8);
        for (asUINT n = depth; n-- > 0;) {
            std::vector<asUINT> vars = variables(c, n);
            o.n(vars.size());
            for (asUINT k : vars) {
                int id = 0;
                asETypeModifiers mods = asTM_NONE;
                c->GetVar(k, n, nullptr, &id, &mods);
                o.n(k);
                if (mods & asTM_INOUTREF) {
                    o.n(2);
                    refs.push_back({number_of, n, 0, k, *(void **)c->GetAddressOfVar(k, n, true, true), id});
                    continue;
                }
                void *p = c->GetAddressOfVar(k, n);
                o.n(p ? 1 : 0);
                if (p) value(o, p, id);
            }
            asIScriptFunction *f = c->GetFunction(n);
            if (returns_there(t, f) && n + 1 < depth) {
                asDWORD *b = frame(c, n);
                if (!b) throw Fail("a function giving an object back, with no variable");
                refs.push_back({number_of, n, 1, 0, *(void **)(b + (f->GetObjectType() ? AS_PTR_SIZE : 0)), 0});
            }
            int pushed = c->GetArgsOnStackCount(n);
            if (pushed < 0) pushed = 0;
            o.n(pushed);
            for (int k = 0; k < pushed; k++) {
                int id = 0;
                asUINT flags = 0;
                void *p = nullptr;
                c->GetArgOnStack(n, k, &id, &flags, &p);
                if (flags & asTM_INOUTREF) {
                    refs.push_back({number_of, n, 2, (asUINT)k, *(void **)p, id});
                } else if (is_object(id)) {
                    void *obj = *(void **)p;
                    o.n(obj ? 1 : 0);
                    if (obj) value(o, id & asTYPEID_OBJHANDLE ? p : obj, id);
                } else {
                    o.raw(p, id == asTYPEID_INT64 || id == asTYPEID_UINT64 || id == asTYPEID_DOUBLE ? 8 : 4);
                }
            }
        }
    }

    // Where `r` points.
    void place(Bytes &o, const Ref &r) {
        if (!r.to) return o.n(NOWHERE);
        // (An argument may be its variable's number yet.)
        if ((size_t)r.to < 0x10000) {
            o.n(NUMBER);
            return o.n((size_t)r.to);
        }
        auto i = known.find(r.to);
        if (i != known.end()) {
            o.n(OBJECT);
            return o.n(i->second);
        }
        asIScriptContext *c = contexts[r.thread];
        for (asUINT n = c->GetCallstackSize(); n-- > 0;)
            for (asUINT k : variables(c, n)) {
                asETypeModifiers mods = asTM_NONE;
                c->GetVar(k, n, nullptr, nullptr, &mods);
                if ((mods & asTM_INOUTREF) || c->GetAddressOfVar(k, n, false, true) != r.to) continue;
                o.n(VARIABLE);
                o.n(n);
                return o.n(k);
            }
        for (asUINT k = 0; k < run->module->GetGlobalVarCount(); k++)
            if (run->module->GetAddressOfGlobalVar(k) == r.to) {
                o.n(GLOBAL);
                return o.n(k);
            }
        for (asUINT k = 0; k < t.g->GetGlobalPropertyCount(); k++) {
            void *p = nullptr;
            if (t.g->GetGlobalPropertyByIndex(k, nullptr, nullptr, nullptr, nullptr, nullptr, &p) >= 0 && p == r.to) {
                o.n(CONSTANT);
                return o.n(k);
            }
        }
        for (size_t k = 0; k < list.size(); k++) {
            if (!list[k].type) continue;
            asITypeInfo *i = t.info(list[k].type);
            if (i->GetFlags() & asOBJ_SCRIPT_OBJECT) {
                asIScriptObject *s = (asIScriptObject *)list[k].at;
                for (asUINT p = 0; p < s->GetPropertyCount(); p++)
                    if (s->GetAddressOfProperty(p) == r.to) {
                        o.n(MEMBER);
                        o.n(k + 1);
                        return o.n(p);
                    }
            } else if (!std::strcmp(i->GetName(), "array")) {
                CScriptArray *a = (CScriptArray *)list[k].at;
                for (asUINT p = 0; p < a->GetSize(); p++)
                    if (a->At(p) == r.to) {
                        o.n(ELEMENT);
                        o.n(k + 1);
                        return o.n(p);
                    }
            }
        }
        // Nothing of the script's (a literal's text): a copy of it.
        if (!r.type || t.counted(r.type) || t.function(r.type)) throw Fail("a reference to nothing known");
        o.n(COPY);
        type(o, r.type);
        value(o, r.to, r.type);
    }

    std::string all(asc_thread *const *threads, size_t n) {
        asIScriptModule *m = run->module;
        roots.n(m->GetGlobalVarCount());
        for (asUINT k = 0; k < m->GetGlobalVarCount(); k++) {
            int id = 0;
            m->GetGlobalVar(k, nullptr, nullptr, &id);
            void *p = m->GetAddressOfGlobalVar(k);
            type(roots, id);
            roots.n(p ? 1 : 0);
            if (p) value(roots, p, id);
        }
        roots.n(run->delegates.size());
        for (auto *f : run->delegates) roots.n(number(f, 0));
        roots.n(n);
        for (size_t k = 0; k < n; k++) thread(threads[k]);
        // Each written may add others.
        size_t done = 0;
        for (; done < list.size(); done++) {
            Object x = list[done];
            object(objects, x);
        }
        Bytes places;
        places.n(refs.size());
        for (const Ref &r : refs) {
            places.n(r.thread);
            places.n(r.level);
            places.n(r.kind);
            places.n(r.index);
            place(places, r);
        }
        if (list.size() != done) throw Fail("a reference to an object of its own");
        Bytes shapes;
        shapes.n(list.size());
        for (const Object &x : list) shape(shapes, x);
        Bytes out;
        out.s(asGetLibraryVersion());
        out.n(type_list.size());
        for (int id : type_list) out.s(t.g->GetTypeDeclaration(id, true));
        for (Bytes *b : {&shapes, &roots, &objects, &places}) out.s(b->b);
        return out.b;
    }
};

struct Loader {
    asc_run *run;
    Types t;
    std::vector<int> types;
    std::vector<Object> list;
    std::vector<asc_thread *> threads;

    explicit Loader(asc_run *r) : run(r), t{r->engine} {}

    int type(Reader &r) {
        size_t n = (size_t)r.n();
        if (n >= types.size()) throw Fail("a type that isn't there");
        return types[n];
    }

    // The object of this number, held once more.
    void *object(size_t n, bool hold = true) {
        if (!n) return nullptr;
        if (n > list.size() || !list[n - 1].at) throw Fail("an object that isn't there");
        const Object &x = list[n - 1];
        if (hold) {
            if (x.type) t.g->AddRefScriptObject(x.at, t.info(x.type));
            else ((asIScriptFunction *)x.at)->AddRef();
        }
        return x.at;
    }

    asIScriptFunction *function(Reader &r, bool hold) {
        switch (r.n()) {
        case 0: return nullptr;
        case 1: {
            size_t n = (size_t)r.n();
            if (n == 0 || n > list.size() || list[n - 1].type) throw Fail("a function that isn't there");
            return (asIScriptFunction *)object(n, hold);
        }
        case 2: {
            asIScriptFunction *f = t.g->GetFunctionById((int)r.n());
            std::string s = r.s();
            if (!f || f->GetFuncType() == asFUNC_SYSTEM || signature(f) != s) throw Fail("another script's: " + s);
            if (hold) f->AddRef();
            return f;
        }
        case 3: {
            asIScriptFunction *f = t.g->GetFunctionById((int)r.n());
            if (!f || f->GetFuncType() != asFUNC_SYSTEM) throw Fail("a function that isn't there");
            if (hold) f->AddRef();
            return f;
        }
        default: throw Fail("a function of no kind");
        }
    }

    void value(Reader &r, Slot s, int type) {
        if (type == asTYPEID_VOID) return;
        if (!is_object(type)) return r.raw(s.at, t.g->GetSizeOfPrimitiveType(type));
        if (t.function(type)) {
            asIScriptFunction *f = function(r, true), *old = *(asIScriptFunction **)s.at;
            *(asIScriptFunction **)s.at = f;
            if (old) old->Release();
            return;
        }
        asITypeInfo *i = t.info(type);
        if ((type & asTYPEID_OBJHANDLE) || (i->GetFlags() & asOBJ_REF)) {
            size_t n = (size_t)r.n();
            void *obj = object(n), *old = *(void **)s.at;
            if (obj && list[n - 1].type != (type & ~HANDLE) && !fits(list[n - 1].type, i)) throw Fail("an object of another type");
            *(void **)s.at = obj;
            if (old) t.g->ReleaseScriptObject(old, i);
            return;
        }
        void *p = s.at;
        if (s.pointer) {
            if (*(void **)p) t.g->ReleaseScriptObject(*(void **)p, i);
            p = asAllocMem(i->GetSize());
            std::memset(p, 0, i->GetSize());
        }
        std::string name = i->GetName();
        if (name == "string") new (p) std::string(r.s());
        else if (name == "dictionaryValue") dictionary_value(r, new (p) CScriptDictValue());
        else if (name == "tableValue") dictionary_value(r, new (p) CScriptTableValue());
        else if (name == "weakref" || name == "const_weakref") {
            CScriptWeakRef *w = new (p) CScriptWeakRef(i);
            // (Set lets go of what it's given.)
            w->Set(object((size_t)r.n()));
        } else if (name == "ref") {
            CScriptHandle *h = new (p) CScriptHandle();
            size_t n = (size_t)r.n();
            if (n) h->Set(object(n, false), t.info(list[n - 1].type));
        } else if ((i->GetFlags() & asOBJ_POD) || name == "datetime") r.raw(p, i->GetSize());
        else throw Fail("a value of type " + name);
        if (s.pointer) *(void **)s.at = p;
    }

    bool fits(int type, asITypeInfo *to) const {
        asITypeInfo *i = type ? t.info(type) : nullptr;
        return i && (i == to || i->DerivesFrom(to) || i->Implements(to));
    }

    template <typename V> void dictionary_value(Reader &r, V *v) {
        Peek<V>::engine(v, t.g);
        if (!r.n()) return;
        int id = type(r);
        if (!is_object(id)) r.raw(&Peek<V>::number(v), 8);
        else {
            Peek<V>::object(v) = nullptr;
            value(r, {&Peek<V>::object(v), true}, id);
        }
        Peek<V>::type(v) = id;
    }

    void make(Reader &r) {
        if (!r.n()) return list.push_back({nullptr, 0, 0, 0});
        int id = type(r);
        size_t owner = (size_t)r.n();
        if (owner) return list.push_back({nullptr, id, owner, (asUINT)r.n()});
        asITypeInfo *i = t.info(id);
        if (!i) throw Fail("an object of no type");
        std::string name = i->GetName();
        void *p = nullptr;
        if (i->GetFlags() & asOBJ_SCRIPT_OBJECT) p = t.g->CreateUninitializedScriptObject(i);
        else if (name == "array") {
            asQWORD n = r.n();
            if (n > 1u << 28) throw Fail("an array too long");
            CScriptArray *a = CScriptArray::Create(i, (asUINT)0);
            a->Reserve((asUINT)n);
            // Its elements put in with no constructor of theirs run.
            size_t each = is_object(a->GetElementTypeId()) ? sizeof(void *) : (size_t)t.g->GetSizeOfPrimitiveType(a->GetElementTypeId());
            Buffer *b = (Buffer *)((char *)a->GetBuffer() - offsetof(Buffer, data));
            if (b->count != 0 || b->room < n) throw Fail("an array's buffer isn't as it was: look at scriptarray.cpp");
            std::memset(b->data, 0, each * (size_t)n);
            b->count = (asDWORD)n;
            p = a;
        } else if (name == "grid") {
            asQWORD w = r.n(), h = r.n();
            if (w > 1u << 20 || h > 1u << 20 || w * h > 1u << 28) throw Fail("a grid too big");
            CScriptGrid *a = CScriptGrid::Create(i);
            int of = a->GetElementTypeId();
            size_t size = offsetof(Buffer, data) + (is_object(of) ? sizeof(void *) : (size_t)t.g->GetSizeOfPrimitiveType(of)) * (size_t)(w * h);
            Buffer *b = (Buffer *)asAllocMem(size), *old = (Buffer *)(a->*cells_of());
            if (!b || old->room || old->count) throw Fail("a grid's buffer isn't as it was: look at scriptgrid.cpp");
            std::memset(b, 0, size);
            b->room = (asDWORD)w;
            b->count = (asDWORD)h;
            asFreeMem(old);
            *(Buffer **)&(a->*cells_of()) = b;
            p = a;
        } else if (name == "dictionary") p = CScriptDictionary::Create(t.g);
        else if (name == "table") p = CScriptTable::Create(t.g);
        else if (name == "any") p = t.g->CreateScriptObject(i);
        if (!p) throw Fail("an object of type " + name + " not made");
        list.push_back({p, id, 0, 0});
    }

    // A member by value: the one its owner was made with.
    void find_member(size_t k, size_t depth = 0) {
        Object &x = list[k];
        if (x.at || !x.owner) return;
        if (x.owner > list.size() || depth > list.size()) throw Fail("a member of nothing");
        find_member(x.owner - 1, depth + 1);
        const Object &o = list[x.owner - 1];
        asITypeInfo *i = o.type && o.at ? t.info(o.type) : nullptr;
        int id = 0;
        if (!i || !(i->GetFlags() & asOBJ_SCRIPT_OBJECT) || i->GetProperty(x.member, nullptr, &id) < 0 || id != x.type) throw Fail("a member of nothing");
        x.at = ((asIScriptObject *)o.at)->GetAddressOfProperty(x.member);
        t.g->AddRefScriptObject(x.at, t.info(id));
    }

    void fill(Reader &r, size_t k) {
        Object &x = list[k];
        if (!x.type) {
            asIScriptFunction *f = function(r, false);
            size_t n = (size_t)r.n();
            // (Its object is made; it's another's place only.)
            void *obj = object(n, false);
            asIScriptFunction *d = f && obj ? t.g->CreateDelegate(f, obj) : nullptr;
            if (!d) throw Fail("a method's handle not made");
            x.at = d;
            return;
        }
        asITypeInfo *i = t.info(x.type);
        if (i->GetFlags() & asOBJ_SCRIPT_OBJECT) {
            for (asUINT p = 0; p < i->GetPropertyCount(); p++) {
                int id = 0, offset = 0;
                bool heap = false;
                i->GetProperty(p, nullptr, &id, nullptr, nullptr, &offset, &heap);
                value(r, {(char *)x.at + offset, heap}, id);
            }
            return;
        }
        std::string name = i->GetName();
        if (name == "array") {
            CScriptArray *a = (CScriptArray *)x.at;
            int id = a->GetElementTypeId();
            size_t each = is_object(id) ? sizeof(void *) : (size_t)t.g->GetSizeOfPrimitiveType(id);
            for (asUINT n = 0; n < a->GetSize(); n++) value(r, {(char *)a->GetBuffer() + n * each, true}, id);
        } else if (name == "grid") {
            CScriptGrid *a = (CScriptGrid *)x.at;
            int id = a->GetElementTypeId();
            size_t each = is_object(id) ? sizeof(void *) : (size_t)t.g->GetSizeOfPrimitiveType(id);
            Buffer *b = (Buffer *)(a->*cells_of());
            for (size_t n = 0; n < (size_t)b->room * b->count; n++) value(r, {b->data + n * each, true}, id);
        } else if (name == "dictionary") {
            for (size_t n = r.count(); n-- > 0;) {
                std::string key = r.s();
                dictionary_value(r, (*(CScriptDictionary *)x.at)[key]);
            }
        } else if (name == "table") {
            for (size_t n = r.count(); n-- > 0;) {
                asQWORD key = r.n();
                dictionary_value(r, (*(CScriptTable *)x.at)[key]);
            }
        } else if (name == "any" && r.n()) {
            int id = type(r);
            CScriptAny *a = (CScriptAny *)x.at;
            if (id & asTYPEID_OBJHANDLE) {
                void *h = nullptr;
                value(r, {&h, true}, id);
                a->Store(&h, id);
                if (h) t.g->ReleaseScriptObject(h, t.info(id));
            } else {
                asQWORD v = 0;
                r.raw(&v, 8);
                a->Store(&v, id);
            }
        }
    }

    void thread(Reader &r) {
        asIScriptContext *c = asc_context(run);
        asc_thread *th = new asc_thread{run, c, 0, false};
        threads.push_back(th);
        if (!c) throw Fail("a thread not made");
        size_t depth = r.count();
        if (!depth) {
            asIScriptFunction *f = function(r, false);
            if (!f || c->Prepare(f) < 0) throw Fail("a thread not begun");
            if (r.n()) value(r, {c->GetAddressOfArg(0), true}, type(r));
            return;
        }
        if (c->StartDeserialization() < 0) throw Fail("a thread not made");
        asIScriptFunction *outer = nullptr;
        for (size_t n = 0; n < depth; n++) {
            asIScriptFunction *f = function(r, false);
            asDWORD v[4];
            r.raw(v, sizeof v);
            void *self = object((size_t)r.n(), false);
            if (!f || f->GetFuncType() != asFUNC_SCRIPT || (f->GetObjectType() != nullptr) != (self != nullptr)) throw Fail("a thread's function");
            if (!n) outer = f;
            if (c->PushFunction(f, self) < 0 || c->SetCallStateRegisters(0, v[0], f, v[1], v[2], v[3]) < 0) throw Fail("a thread's calls");
        }
        asIScriptFunction *first = function(r, false);
        asDWORD sp, args;
        asQWORD reg;
        r.raw(&sp, 4);
        r.raw(&args, 4);
        r.raw(&reg, 8);
        if (!first || !outer) throw Fail("a thread of no function");
        // (It holds the function it began with: its first call's till now.)
        first->AddRef();
        if (c->SetStateRegisters(0, nullptr, first, sp, args, reg, nullptr, nullptr) < 0) throw Fail("a thread's state");
        outer->Release();
        // Its frames, not run, hold what the memory had: all 0 first.
        for (asUINT n = 0; n < depth; n++) {
            asDWORD base = 0, top = 0;
            c->GetCallStateRegisters(n, &base, nullptr, nullptr, &top, nullptr);
            asDWORD *b = frame(c, n);
            if (b && base > top) std::memset(b - (base - top), 0, sizeof(asDWORD) * (base - top));
        }
        for (asUINT n = (asUINT)depth; n-- > 0;) {
            for (size_t left = r.count(); left-- > 0;) {
                asUINT k = (asUINT)r.n();
                asQWORD what = r.n();
                int id = 0;
                bool heap = false;
                if (c->GetVar(k, n, nullptr, &id, nullptr, &heap) < 0) throw Fail("a variable that isn't there");
                void *at = c->GetAddressOfVar(k, n, true, true);
                // (A parameter is where its caller put it.)
                if (is_object(id) && (heap || (id & asTYPEID_OBJHANDLE) || t.function(id))) *(void **)at = nullptr;
                if (what == 1) value(r, {at, heap}, id);
            }
            int pushed = (int)r.n();
            if (pushed && c->GetArgsOnStackCount(n) != pushed) throw Fail("what's pushed for a call");
            for (int k = 0; k < pushed; k++) {
                int id = 0;
                asUINT flags = 0;
                void *p = nullptr;
                c->GetArgOnStack(n, k, &id, &flags, &p);
                if (flags & asTM_INOUTREF) continue;
                if (is_object(id)) {
                    *(void **)p = nullptr;
                    if (r.n()) value(r, {p, true}, id);
                } else r.raw(p, id == asTYPEID_INT64 || id == asTYPEID_UINT64 || id == asTYPEID_DOUBLE ? 8 : 4);
            }
        }
        if (c->FinishDeserialization() < 0) throw Fail("a thread not finished");
    }

    void *place(Reader &r, asIScriptContext *c) {
        switch (r.n()) {
        case NOWHERE: return nullptr;
        case NUMBER: return (void *)(size_t)r.n();
        case OBJECT: return object((size_t)r.n(), false);
        case VARIABLE: {
            asUINT n = (asUINT)r.n(), k = (asUINT)r.n();
            return c->GetAddressOfVar(k, n, false, true);
        }
        case GLOBAL: return run->module->GetAddressOfGlobalVar((asUINT)r.n());
        case CONSTANT: {
            void *p = nullptr;
            t.g->GetGlobalPropertyByIndex((asUINT)r.n(), nullptr, nullptr, nullptr, nullptr, nullptr, &p);
            return p;
        }
        case MEMBER: {
            size_t k = (size_t)r.n();
            void *p = object(k, false);
            asUINT n = (asUINT)r.n();
            if (!p || !(t.info(list[k - 1].type)->GetFlags() & asOBJ_SCRIPT_OBJECT)) throw Fail("a member of nothing");
            return ((asIScriptObject *)p)->GetAddressOfProperty(n);
        }
        case ELEMENT: {
            size_t k = (size_t)r.n();
            void *p = object(k, false);
            asUINT n = (asUINT)r.n();
            if (!p || !list[k - 1].type || std::strcmp(t.info(list[k - 1].type)->GetName(), "array")) throw Fail("an element of nothing");
            return ((CScriptArray *)p)->At(n);
        }
        case COPY: {
            int id = type(r);
            void *p = nullptr;
            if (!is_object(id) || (id & asTYPEID_OBJHANDLE)) {
                p = asAllocMem(8);
                std::memset(p, 0, 8);
                value(r, {p, true}, id);
            } else value(r, {&p, true}, id);
            run->kept.push_back(p);
            return p;
        }
        default: throw Fail("a reference of no kind");
        }
    }

    void all(Reader r) {
        std::string version = r.s();
        if (version != asGetLibraryVersion()) throw Fail("saved by AngelScript " + version + ", this is " + asGetLibraryVersion());
        for (size_t n = r.count(); n-- > 0;) {
            std::string d = r.s();
            int id = run->module->GetTypeIdByDecl(d.c_str());
            if (id < 0) throw Fail("no type " + d + " in the script");
            types.push_back(id);
        }
        std::string parts[4];
        for (auto &p : parts) p = r.s();
        auto reader = [&](int k) { return Reader{parts[k].data(), parts[k].data() + parts[k].size()}; };
        Reader shapes = reader(0);
        for (size_t n = shapes.count(); n-- > 0;) make(shapes);
        for (size_t k = 0; k < list.size(); k++) find_member(k);
        // Methods' handles first: what holds one holds it as it's filled.
        // (Each object's bytes are found by reading those before it: the
        // handles are read in a pass of their own, by what they were told.)
        delegates(reader(2));
        Reader objects = reader(2);
        for (size_t k = 0; k < list.size(); k++) {
            if (list[k].type) fill(objects, k);
            else {
                function(objects, false);
                objects.n();
            }
        }
        Reader roots = reader(1);
        asIScriptModule *m = run->module;
        if (roots.n() != m->GetGlobalVarCount()) throw Fail("another script's globals");
        auto &globals = static_cast<asCModule *>(m)->*globals_of();
        for (asUINT k = 0; k < m->GetGlobalVarCount(); k++) {
            int id = 0;
            m->GetGlobalVar(k, nullptr, nullptr, &id);
            if (type(roots) != id) throw Fail("a global of another type");
            if (roots.n()) value(roots, {globals.Get(k)->GetAddressOfValue(), true}, id);
        }
        for (size_t n = roots.count(); n-- > 0;) run->delegates.push_back((asIScriptFunction *)object((size_t)roots.n()));
        for (size_t n = roots.count(); n-- > 0;) thread(roots);
        Reader places = reader(3);
        for (size_t n = places.count(); n-- > 0;) {
            size_t th = (size_t)places.n();
            asUINT level = (asUINT)places.n();
            asQWORD kind = places.n();
            asUINT index = (asUINT)places.n();
            if (th >= threads.size()) throw Fail("a reference of no thread");
            asIScriptContext *c = threads[th]->ctx;
            void *to = place(places, c), *at = nullptr;
            if (kind == 0) at = c->GetAddressOfVar(index, level, true, true);
            else if (kind == 1) {
                asDWORD *b = frame(c, level);
                at = b ? b + (c->GetFunction(level)->GetObjectType() ? AS_PTR_SIZE : 0) : nullptr;
            } else {
                int id;
                asUINT flags;
                if (c->GetArgsOnStackCount(level) > (int)index) c->GetArgOnStack(level, index, &id, &flags, &at);
            }
            if (!at) throw Fail("a reference with no place");
            *(void **)at = to;
        }
        release();
    }

    // What `make` held of each.
    void release() {
        for (Object &x : list) {
            if (!x.at) continue;
            if (x.type) t.g->ReleaseScriptObject(x.at, t.info(x.type));
            else ((asIScriptFunction *)x.at)->Release();
        }
        list.clear();
    }

    // The bytes of an object's value passed over.
    void skip(Reader &r, int type) {
        if (type == asTYPEID_VOID) return;
        char b[8];
        if (!is_object(type)) return r.raw(b, t.g->GetSizeOfPrimitiveType(type));
        if (t.function(type)) return skip_function(r);
        asITypeInfo *i = t.info(type);
        std::string name = i->GetName();
        if ((type & asTYPEID_OBJHANDLE) || (i->GetFlags() & asOBJ_REF) || name == "weakref" || name == "const_weakref" || name == "ref") r.n();
        else if (name == "string") r.s();
        else if (name == "dictionaryValue" || name == "tableValue") skip_dictionary_value(r);
        else {
            std::string x(i->GetSize(), 0);
            r.raw(&x[0], x.size());
        }
    }
    void skip_function(Reader &r) {
        switch (r.n()) {
        case 0: return;
        case 2: r.n(); r.s(); return;
        default: r.n();
        }
    }
    void skip_dictionary_value(Reader &r) {
        if (!r.n()) return;
        int id = type(r);
        char b[8];
        if (is_object(id)) skip(r, id);
        else r.raw(b, 8);
    }
    void delegates(Reader r) {
        for (size_t k = 0; k < list.size(); k++) {
            const Object &x = list[k];
            if (!x.type) {
                fill(r, k);
                continue;
            }
            asITypeInfo *i = t.info(x.type);
            std::string name = i->GetName();
            if (i->GetFlags() & asOBJ_SCRIPT_OBJECT) {
                for (asUINT p = 0; p < i->GetPropertyCount(); p++) {
                    int id = 0;
                    i->GetProperty(p, nullptr, &id);
                    skip(r, id);
                }
            } else if (name == "array") {
                CScriptArray *a = (CScriptArray *)x.at;
                for (asUINT n = 0; n < a->GetSize(); n++) skip(r, a->GetElementTypeId());
            } else if (name == "grid") {
                CScriptGrid *a = (CScriptGrid *)x.at;
                for (asUINT n = 0; n < a->GetWidth() * a->GetHeight(); n++) skip(r, a->GetElementTypeId());
            } else if (name == "dictionary" || name == "table") {
                for (size_t n = r.count(); n-- > 0;) {
                    if (name == "table") r.n();
                    else r.s();
                    skip_dictionary_value(r);
                }
            } else if (name == "any" && r.n()) {
                int id = type(r);
                char b[8];
                if (is_object(id)) skip(r, id);
                else r.raw(b, 8);
            }
        }
    }
};

thread_local std::string said, saved;

} // namespace

extern "C" {

// The state of the script and these threads asleep: its bytes (valid till
// it's asked again), or null and why not.
const char *asc_save(asc_run *r, asc_thread *const *threads, size_t n, size_t *len, const char **why) {
    try {
        saved = Writer(r).all(threads, n);
        *len = saved.size();
        return saved.data();
    } catch (const std::exception &e) {
        said = e.what();
        *why = said.c_str();
        return nullptr;
    }
}

// It made again in the same script built anew, nothing of it run: the threads
// (`n` at most), or -1 and why not (the script then is of no use).
int asc_load(asc_run *r, const char *bytes, size_t len, asc_thread **threads, size_t n, const char **why) {
    Loader l(r);
    try {
        l.all(Reader{bytes, bytes + len});
        if (l.threads.size() != n) throw Fail("the threads aren't those saved");
        for (size_t k = 0; k < n; k++) threads[k] = l.threads[k];
        return 0;
    } catch (const std::exception &e) {
        said = e.what();
        *why = said.c_str();
        // (A thread half made isn't let go: what it holds isn't known.)
        return -1;
    }
}

}
