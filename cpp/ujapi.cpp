// What UjAPI's AngelScript registers over the add-ons as they come, held
// against its AngelScriptParser's as.predefined (`as-check --predefined`
// writes ours alike): `dictionary` and `table` taking `int` and `uint`
// (their values too), the math add-on's IEEE functions and closeTo (by the
// generic calling convention, which the add-on's generic path lacks), and
// `grid<T>` (the add-on has only the native calling convention), a
// handle's `T(int)`.

#include <angelscript.h>
#include "scriptdictionary/scriptdictionary.h"
#include "scriptgrid/scriptgrid.h"
#include "scripttable/scripttable.h"

#include <cassert>
#include <cmath>
#include <string>
#include <cstring>

// The dictionary add-on's, and the table's alike: an `int` or `uint` set,
// got (as an int64), a value made of one and read as one.
template <typename Dict, typename Key, typename Value, typename Int>
struct Ints {
    static void set(asIScriptGeneric *gen) {
        Dict *d = (Dict *)gen->GetObject();
        Key *key = *(Key **)gen->GetAddressOfArg(0);
        Int v = **(Int **)gen->GetAddressOfArg(1);
        d->Set(*key, (asINT64)v);
    }
    static void get(asIScriptGeneric *gen) {
        Dict *d = (Dict *)gen->GetObject();
        Key *key = *(Key **)gen->GetAddressOfArg(0);
        asINT64 v = 0;
        bool ok = d->Get(*key, v);
        if (ok) **(Int **)gen->GetAddressOfArg(1) = (Int)v;
        *(bool *)gen->GetAddressOfReturnLocation() = ok;
    }
    static void assign(asIScriptGeneric *gen) {
        Value *self = (Value *)gen->GetObject();
        self->Set((asINT64)(Int)gen->GetArgDWord(0));
        *(Value **)gen->GetAddressOfReturnLocation() = self;
    }
    static void conv(asIScriptGeneric *gen) {
        Value *self = (Value *)gen->GetObject();
        asINT64 v = 0;
        self->Get(v);
        *(Int *)gen->GetAddressOfReturnLocation() = (Int)v;
    }
};

template <typename Dict, typename Key, typename Value>
static int register_ints(asIScriptEngine *g, const char *dict, const char *key, const char *value) {
    typedef Ints<Dict, Key, Value, int> I;
    typedef Ints<Dict, Key, Value, asUINT> U;
    std::string k = std::string("const ") + key + "&in";
    std::string v = value;
    int r;
    if ((r = g->RegisterObjectMethod(value, (v + "& opAssign(int)").c_str(), asFUNCTION(I::assign), asCALL_GENERIC)) < 0) return r;
    if ((r = g->RegisterObjectMethod(value, "int opConv()", asFUNCTION(I::conv), asCALL_GENERIC)) < 0) return r;
    if ((r = g->RegisterObjectMethod(dict, ("void set(" + k + ", const int&in)").c_str(), asFUNCTION(I::set), asCALL_GENERIC)) < 0) return r;
    if ((r = g->RegisterObjectMethod(dict, ("bool get(" + k + ", int&out) const").c_str(), asFUNCTION(I::get), asCALL_GENERIC)) < 0) return r;
    if ((r = g->RegisterObjectMethod(dict, ("void set(" + k + ", const uint&in)").c_str(), asFUNCTION(U::set), asCALL_GENERIC)) < 0) return r;
    return g->RegisterObjectMethod(dict, ("bool get(" + k + ", uint&out) const").c_str(), asFUNCTION(U::get), asCALL_GENERIC);
}

static void fp_from_ieee(asIScriptGeneric *gen) {
    asUINT raw = gen->GetArgDWord(0);
    float f;
    std::memcpy(&f, &raw, 4);
    gen->SetReturnFloat(f);
}
static void fp_to_ieee(asIScriptGeneric *gen) {
    float f = gen->GetArgFloat(0);
    asUINT raw;
    std::memcpy(&raw, &f, 4);
    // (What isn't a number has other bits on x86 than on ARM: one here.)
    gen->SetReturnDWord(f != f ? 0xFFC00000u : raw);
}
static void fp_from_ieee64(asIScriptGeneric *gen) {
    asQWORD raw = gen->GetArgQWord(0);
    double d;
    std::memcpy(&d, &raw, 8);
    gen->SetReturnDouble(d);
}
static void fp_to_ieee64(asIScriptGeneric *gen) {
    double d = gen->GetArgDouble(0);
    asQWORD raw;
    std::memcpy(&raw, &d, 8);
    gen->SetReturnQWord(d != d ? 0xFFF8000000000000ull : raw);
}
// The add-on's closeTo: a relative difference within epsilon.
static void close_to(asIScriptGeneric *gen) {
    float a = gen->GetArgFloat(0), b = gen->GetArgFloat(1), eps = gen->GetArgFloat(2);
    float diff = std::fabs(a - b);
    gen->SetReturnByte((a == 0 || b == 0) ? diff < eps : diff / (std::fabs(a) + std::fabs(b)) < eps);
}
static void close_to64(asIScriptGeneric *gen) {
    double a = gen->GetArgDouble(0), b = gen->GetArgDouble(1), eps = gen->GetArgDouble(2);
    double diff = std::fabs(a - b);
    gen->SetReturnByte((a == 0 || b == 0) ? diff < eps : diff / (std::fabs(a) + std::fabs(b)) < eps);
}

// grid<T>, as the add-on registers it natively.
// The add-on's ScriptGridTemplateCallback (static there), as it is.
static bool grid_template(asITypeInfo *ti, bool &dontGarbageCollect)
{
	// Make sure the subtype can be instantiated with a default factory/constructor,
	// otherwise we won't be able to instantiate the elements.
	int typeId = ti->GetSubTypeId();
	if( typeId == asTYPEID_VOID )
		return false;
	if( (typeId & asTYPEID_MASK_OBJECT) && !(typeId & asTYPEID_OBJHANDLE) )
	{
		asITypeInfo *subtype = ti->GetEngine()->GetTypeInfoById(typeId);
		asQWORD flags = subtype->GetFlags();
		if( (flags & asOBJ_VALUE) && !(flags & asOBJ_POD) )
		{
			// Verify that there is a default constructor
			bool found = false;
			for( asUINT n = 0; n < subtype->GetBehaviourCount(); n++ )
			{
				asEBehaviours beh;
				asIScriptFunction *func = subtype->GetBehaviourByIndex(n, &beh);
				if( beh != asBEHAVE_CONSTRUCT ) continue;

				if( func->GetParamCount() == 0 )
				{
					// Found the default constructor
					found = true;
					break;
				}
			}

			if( !found )
			{
				// There is no default constructor
				ti->GetEngine()->WriteMessage("array", 0, 0, asMSGTYPE_ERROR, "The subtype has no default constructor");
				return false;
			}
		}
		else if( (flags & asOBJ_REF) )
		{
			bool found = false;

			// If value assignment for ref type has been disabled then the array
			// can be created if the type has a default factory function
			if( !ti->GetEngine()->GetEngineProperty(asEP_DISALLOW_VALUE_ASSIGN_FOR_REF_TYPE) )
			{
				// Verify that there is a default factory
				for( asUINT n = 0; n < subtype->GetFactoryCount(); n++ )
				{
					asIScriptFunction *func = subtype->GetFactoryByIndex(n);
					if( func->GetParamCount() == 0 )
					{
						// Found the default factory
						found = true;
						break;
					}
				}
			}

			if( !found )
			{
				// No default factory
				ti->GetEngine()->WriteMessage("array", 0, 0, asMSGTYPE_ERROR, "The subtype has no default factory");
				return false;
			}
		}

		// If the object type is not garbage collected then the array also doesn't need to be
		if( !(flags & asOBJ_GC) )
			dontGarbageCollect = true;
	}
	else if( !(typeId & asTYPEID_OBJHANDLE) )
	{
		// Arrays with primitives cannot form circular references,
		// thus there is no need to garbage collect them
		dontGarbageCollect = true;
	}
	else
	{
		assert( typeId & asTYPEID_OBJHANDLE );

		// It is not necessary to set the array as garbage collected for all handle types.
		// If it is possible to determine that the handle cannot refer to an object type
		// that can potentially form a circular reference with the array then it is not 
		// necessary to make the array garbage collected.
		asITypeInfo *subtype = ti->GetEngine()->GetTypeInfoById(typeId);
		asQWORD flags = subtype->GetFlags();
		if( !(flags & asOBJ_GC) )
		{
			if( (flags & asOBJ_SCRIPT_OBJECT) )
			{
				// Even if a script class is by itself not garbage collected, it is possible
				// that classes that derive from it may be, so it is not possible to know 
				// that no circular reference can occur.
				if( (flags & asOBJ_NOINHERIT) )
				{
					// A script class declared as final cannot be inherited from, thus
					// we can be certain that the object cannot be garbage collected.
					dontGarbageCollect = true;
				}
			}
			else
			{
				// For application registered classes we assume the application knows
				// what it is doing and don't mark the array as garbage collected unless
				// the type is also garbage collected.
				dontGarbageCollect = true;
			}
		}
	}

	// The type is ok
	return true;
}
static void grid_callback(asIScriptGeneric *gen) {
    asITypeInfo *ti = *(asITypeInfo **)gen->GetAddressOfArg(0);
    bool *dont = *(bool **)gen->GetAddressOfArg(1);
    *(bool *)gen->GetAddressOfReturnLocation() = grid_template(ti, *dont);
}
static void grid_new(asIScriptGeneric *gen) {
    *(CScriptGrid **)gen->GetAddressOfReturnLocation() = CScriptGrid::Create(*(asITypeInfo **)gen->GetAddressOfArg(0));
}
static void grid_new_sized(asIScriptGeneric *gen) {
    *(CScriptGrid **)gen->GetAddressOfReturnLocation() = CScriptGrid::Create(*(asITypeInfo **)gen->GetAddressOfArg(0), gen->GetArgDWord(1), gen->GetArgDWord(2));
}
static void grid_new_filled(asIScriptGeneric *gen) {
    *(CScriptGrid **)gen->GetAddressOfReturnLocation() = CScriptGrid::Create(*(asITypeInfo **)gen->GetAddressOfArg(0), gen->GetArgDWord(1), gen->GetArgDWord(2), gen->GetArgAddress(3));
}
static void grid_new_list(asIScriptGeneric *gen) {
    *(CScriptGrid **)gen->GetAddressOfReturnLocation() = CScriptGrid::Create(*(asITypeInfo **)gen->GetAddressOfArg(0), *(void **)gen->GetAddressOfArg(1));
}
static void grid_addref(asIScriptGeneric *gen) { ((CScriptGrid *)gen->GetObject())->AddRef(); }
static void grid_release(asIScriptGeneric *gen) { ((CScriptGrid *)gen->GetObject())->Release(); }
static void grid_at(asIScriptGeneric *gen) {
    *(void **)gen->GetAddressOfReturnLocation() = ((CScriptGrid *)gen->GetObject())->At(gen->GetArgDWord(0), gen->GetArgDWord(1));
}
static void grid_resize(asIScriptGeneric *gen) { ((CScriptGrid *)gen->GetObject())->Resize(gen->GetArgDWord(0), gen->GetArgDWord(1)); }
static void grid_width(asIScriptGeneric *gen) { gen->SetReturnDWord(((CScriptGrid *)gen->GetObject())->GetWidth()); }
static void grid_height(asIScriptGeneric *gen) { gen->SetReturnDWord(((CScriptGrid *)gen->GetObject())->GetHeight()); }
static void grid_refcount(asIScriptGeneric *gen) { gen->SetReturnDWord(((CScriptGrid *)gen->GetObject())->GetRefCount()); }
static void grid_setflag(asIScriptGeneric *gen) { ((CScriptGrid *)gen->GetObject())->SetFlag(); }
static void grid_getflag(asIScriptGeneric *gen) { gen->SetReturnByte(((CScriptGrid *)gen->GetObject())->GetFlag()); }
static void grid_enum(asIScriptGeneric *gen) { ((CScriptGrid *)gen->GetObject())->EnumReferences(gen->GetEngine()); }
static void grid_releaseall(asIScriptGeneric *gen) { ((CScriptGrid *)gen->GetObject())->ReleaseAllHandles(gen->GetEngine()); }

static int register_grid(asIScriptEngine *g) {
    const char *t = "grid<T>";
    int r;
#define TRY(x) if ((r = (x)) < 0) return r
    TRY(g->RegisterObjectType("grid<class T>", 0, asOBJ_REF | asOBJ_GC | asOBJ_TEMPLATE));
    TRY(g->RegisterObjectBehaviour(t, asBEHAVE_TEMPLATE_CALLBACK, "bool f(int&in, bool&out)", asFUNCTION(grid_callback), asCALL_GENERIC));
    TRY(g->RegisterObjectBehaviour(t, asBEHAVE_FACTORY, "grid<T>@ f(int&in)", asFUNCTION(grid_new), asCALL_GENERIC));
    TRY(g->RegisterObjectBehaviour(t, asBEHAVE_FACTORY, "grid<T>@ f(int&in, uint, uint)", asFUNCTION(grid_new_sized), asCALL_GENERIC));
    TRY(g->RegisterObjectBehaviour(t, asBEHAVE_FACTORY, "grid<T>@ f(int&in, uint, uint, const T &in)", asFUNCTION(grid_new_filled), asCALL_GENERIC));
    TRY(g->RegisterObjectBehaviour(t, asBEHAVE_LIST_FACTORY, "grid<T>@ f(int&in type, int&in list) {repeat {repeat_same T}}", asFUNCTION(grid_new_list), asCALL_GENERIC));
    TRY(g->RegisterObjectBehaviour(t, asBEHAVE_ADDREF, "void f()", asFUNCTION(grid_addref), asCALL_GENERIC));
    TRY(g->RegisterObjectBehaviour(t, asBEHAVE_RELEASE, "void f()", asFUNCTION(grid_release), asCALL_GENERIC));
    TRY(g->RegisterObjectMethod(t, "T &opIndex(uint, uint)", asFUNCTION(grid_at), asCALL_GENERIC));
    TRY(g->RegisterObjectMethod(t, "const T &opIndex(uint, uint) const", asFUNCTION(grid_at), asCALL_GENERIC));
    TRY(g->RegisterObjectMethod(t, "void resize(uint width, uint height)", asFUNCTION(grid_resize), asCALL_GENERIC));
    TRY(g->RegisterObjectMethod(t, "uint width() const", asFUNCTION(grid_width), asCALL_GENERIC));
    TRY(g->RegisterObjectMethod(t, "uint height() const", asFUNCTION(grid_height), asCALL_GENERIC));
    TRY(g->RegisterObjectBehaviour(t, asBEHAVE_GETREFCOUNT, "int f()", asFUNCTION(grid_refcount), asCALL_GENERIC));
    TRY(g->RegisterObjectBehaviour(t, asBEHAVE_SETGCFLAG, "void f()", asFUNCTION(grid_setflag), asCALL_GENERIC));
    TRY(g->RegisterObjectBehaviour(t, asBEHAVE_GETGCFLAG, "bool f()", asFUNCTION(grid_getflag), asCALL_GENERIC));
    TRY(g->RegisterObjectBehaviour(t, asBEHAVE_ENUMREFS, "void f(int&in)", asFUNCTION(grid_enum), asCALL_GENERIC));
    TRY(g->RegisterObjectBehaviour(t, asBEHAVE_RELEASEREFS, "void f(int&in)", asFUNCTION(grid_releaseall), asCALL_GENERIC));
#undef TRY
    return 0;
}

static void handle_none(asIScriptGeneric *gen) { *(asUINT *)gen->GetObject() = 0; }
static void handle_from_int(asIScriptGeneric *gen) { *(asUINT *)gen->GetObject() = gen->GetArgDWord(0); }

extern "C" {

// UjAPI's additions to the add-ons (see the top): 0, or the first failure.
int asc_ujapi_addons(asIScriptEngine *g) {
    int r;
    if ((r = register_grid(g)) < 0) return r;
    if ((r = register_ints<CScriptDictionary, dictKey_t, CScriptDictValue>(g, "dictionary", "string", "dictionaryValue")) < 0) return r;
    if ((r = register_ints<CScriptTable, tableKey_t, CScriptTableValue>(g, "table", "uint64", "tableValue")) < 0) return r;
    if ((r = g->RegisterGlobalFunction("float fpFromIEEE(uint)", asFUNCTION(fp_from_ieee), asCALL_GENERIC)) < 0) return r;
    if ((r = g->RegisterGlobalFunction("uint fpToIEEE(float)", asFUNCTION(fp_to_ieee), asCALL_GENERIC)) < 0) return r;
    if ((r = g->RegisterGlobalFunction("double fpFromIEEE(uint64)", asFUNCTION(fp_from_ieee64), asCALL_GENERIC)) < 0) return r;
    if ((r = g->RegisterGlobalFunction("uint64 fpToIEEE(double)", asFUNCTION(fp_to_ieee64), asCALL_GENERIC)) < 0) return r;
    if ((r = g->RegisterGlobalFunction("bool closeTo(float, float, float = 0.00001f)", asFUNCTION(close_to), asCALL_GENERIC)) < 0) return r;
    return g->RegisterGlobalFunction("bool closeTo(double, double, double = 0.0000000001)", asFUNCTION(close_to64), asCALL_GENERIC);
}

// A handle type's `T(int)`: an int where a handle goes (its id). And `T()`,
// which UjAPI hasn't: `unit u;` is nil, not what the memory had.
int asc_handle_from_int(asIScriptEngine *g, const char *type) {
    int r = g->RegisterObjectBehaviour(type, asBEHAVE_CONSTRUCT, "void f()", asFUNCTION(handle_none), asCALL_GENERIC);
    if (r < 0) return r;
    return g->RegisterObjectBehaviour(type, asBEHAVE_CONSTRUCT, "void f(int)", asFUNCTION(handle_from_int), asCALL_GENERIC);
}

}
