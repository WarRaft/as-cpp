// as-cpp: UjAPI's `table` (see scripttable.h).
#include <assert.h>
#include <string.h>
#include "scripttable.h"
#include "scriptarray/scriptarray.h"

BEGIN_AS_NAMESPACE

using namespace std;

//------------------------------------------------------------------------
// Object types are cached as user data to avoid costly runtime lookups

// We just define a number here that we assume nobody else is using for
// object type user data. The add-ons have reserved the numbers 1000
// through 1999 for this purpose, so we should be fine.
const asPWORD TABLE_CACHE = 1103;

// This cache holds the object type of the dictionary type and array type
// so it isn't necessary to look this up each time the dictionary or array
// is created.
struct STableCache
{
	asITypeInfo *dictType;
	asITypeInfo *arrayType;
	asITypeInfo *keyType;

	// This is called from RegisterScriptTable
	static void Setup(asIScriptEngine *engine)
	{
		STableCache *cache = reinterpret_cast<STableCache*>(engine->GetUserData(TABLE_CACHE));
		if( cache == 0 )
		{
			cache = new STableCache;
			engine->SetUserData(cache, TABLE_CACHE);
			engine->SetEngineUserDataCleanupCallback(STableCache::Cleanup, TABLE_CACHE);

			cache->dictType = engine->GetTypeInfoByName("table");
			cache->arrayType = engine->GetTypeInfoByDecl("array<uint64>");
			cache->keyType = 0; // a uint64: no type of its own
		}
	}

	// This is called from the engine when shutting down
	static void Cleanup(asIScriptEngine *engine)
	{
		STableCache *cache = reinterpret_cast<STableCache*>(engine->GetUserData(TABLE_CACHE));
		if( cache )
			delete cache;
	}
};

//--------------------------------------------------------------------------
// CScriptTable implementation

CScriptTable *CScriptTable::Create(asIScriptEngine *engine)
{
	// Use the custom memory routine from AngelScript to allow application to better control how much memory is used
	CScriptTable *obj = (CScriptTable*)asAllocMem(sizeof(CScriptTable));
	new(obj) CScriptTable(engine);
	return obj;
}

CScriptTable *CScriptTable::Create(asBYTE *buffer)
{
	// Use the custom memory routine from AngelScript to allow application to better control how much memory is used
	CScriptTable *obj = (CScriptTable*)asAllocMem(sizeof(CScriptTable));
	new(obj) CScriptTable(buffer);
	return obj;
}

CScriptTable::CScriptTable(asIScriptEngine *engine)
{
	Init(engine);
}

void CScriptTable::Init(asIScriptEngine *e)
{
	// We start with one reference
	refCount = 1;
	gcFlag = false;
	iterGuard = 0;

	// Keep a reference to the engine for as long as we live
	// We don't increment the reference counter, because the
	// engine will hold a pointer to the object in the GC.
	engine = e;

	// The dictionary object type is cached to avoid dynamically parsing it each time
	STableCache *cache = reinterpret_cast<STableCache*>(engine->GetUserData(TABLE_CACHE));

	// Notify the garbage collector of this object
	engine->NotifyGarbageCollectorOfNewObject(this, cache->dictType);
}

CScriptTable::CScriptTable(asBYTE *buffer)
{
	// This constructor will always be called from a script
	// so we can get the engine from the active context
	asIScriptContext *ctx = asGetActiveContext();
	Init(ctx->GetEngine());

	// Determine if the dictionary key type is registered as reference type or value type
	STableCache& cache = *reinterpret_cast<STableCache*>(engine->GetUserData(TABLE_CACHE));
	bool keyAsRef = cache.keyType && (cache.keyType->GetFlags() & asOBJ_REF) ? true : false;

	// Initialize the dictionary from the buffer
	asUINT length = *(asUINT*)buffer;
	buffer += 4;

	while( length-- )
	{
		// Align the buffer pointer on a 4 byte boundary in
		// case previous value was smaller than 4 bytes
		if( asPWORD(buffer) & 0x3 )
			buffer += 4 - (asPWORD(buffer) & 0x3);

		// Get the name value pair from the buffer and insert it in the dictionary
		tableKey_t name;
		if (keyAsRef)
		{
			name = **(tableKey_t**)buffer;
			buffer += sizeof(tableKey_t*);
		}
		else
		{
			memcpy(&name, buffer, sizeof(tableKey_t));
			buffer += sizeof(tableKey_t);
		}

		// Get the type id of the value
		int typeId = *(int*)buffer;
		buffer += sizeof(int);

		// Depending on the type id, the value will inline in the buffer or a pointer
		void *ref = (void*)buffer;

		if( typeId >= asTYPEID_INT8 && typeId <= asTYPEID_DOUBLE )
		{
			// Convert primitive values to either int64 or double, so we can use the overloaded Set methods
			asINT64 i64;
			double d;
			switch( typeId )
			{
			case asTYPEID_INT8:   i64 = *(char*)          ref; break;
			case asTYPEID_INT16:  i64 = *(short*)         ref; break;
			case asTYPEID_INT32:  i64 = *(int*)           ref; break;
			case asTYPEID_INT64:  i64 = *(asINT64*)       ref; break;
			case asTYPEID_UINT8:  i64 = *(unsigned char*) ref; break;
			case asTYPEID_UINT16: i64 = *(unsigned short*)ref; break;
			case asTYPEID_UINT32: i64 = *(unsigned int*)  ref; break;
			case asTYPEID_UINT64: i64 = *(asINT64*)       ref; break;
			case asTYPEID_FLOAT:  d   = *(float*)         ref; break;
			case asTYPEID_DOUBLE: d   = *(double*)        ref; break;
			}

			if( typeId >= asTYPEID_FLOAT )
				Set(name, d);
			else
				Set(name, i64);
		}
		else
		{
			if( (typeId & asTYPEID_MASK_OBJECT) &&
				!(typeId & asTYPEID_OBJHANDLE) &&
				(engine->GetTypeInfoById(typeId)->GetFlags() & asOBJ_REF) )
			{
				// Dereference the pointer to get the reference to the actual object
				ref = *(void**)ref;
			}

			Set(name, ref, typeId);
		}

		// Advance the buffer pointer with the size of the value
		if( typeId & asTYPEID_MASK_OBJECT )
		{
			asITypeInfo *ti = engine->GetTypeInfoById(typeId);
			if( ti->GetFlags() & asOBJ_VALUE )
				buffer += ti->GetSize();
			else
				buffer += sizeof(void*);
		}
		else if( typeId == 0 )
		{
			// null pointer
			buffer += sizeof(void*);
		}
		else
		{
			buffer += engine->GetSizeOfPrimitiveType(typeId);
		}
	}
}

CScriptTable::~CScriptTable()
{
	// Delete all keys and values
	DeleteAll();
}

void CScriptTable::AddRef() const
{
	// We need to clear the GC flag
	gcFlag = false;
	asAtomicInc(refCount);
}

void CScriptTable::Release() const
{
	// We need to clear the GC flag
	gcFlag = false;
	if( asAtomicDec(refCount) == 0 )
	{
		this->~CScriptTable();
		asFreeMem(const_cast<CScriptTable*>(this));
	}
}

int CScriptTable::GetRefCount()
{
	return refCount;
}

void CScriptTable::SetGCFlag()
{
	gcFlag = true;
}

bool CScriptTable::GetGCFlag()
{
	return gcFlag;
}

void CScriptTable::EnumReferences(asIScriptEngine *inEngine)
{
	// TODO: If garbage collection can be done from a separate thread, then this method must be
	//       protected so that it doesn't get lost during the iteration if the dictionary is modified

	// Call the gc enum callback for each of the objects
	tableMap_t::iterator it;
	for( it = dict.begin(); it != dict.end(); it++ )
	{
		if (it->second.m_typeId & asTYPEID_MASK_OBJECT)
		{
			asITypeInfo *subType = engine->GetTypeInfoById(it->second.m_typeId);
			if ((subType->GetFlags() & asOBJ_VALUE) && (subType->GetFlags() & asOBJ_GC))
			{
				// For value types we need to forward the enum callback
				// to the object so it can decide what to do
				engine->ForwardGCEnumReferences(it->second.m_valueObj, subType);
			}
			else
			{
				// For others, simply notify the GC about the reference
				inEngine->GCEnumCallback(it->second.m_valueObj);
			}
		}
	}
}

void CScriptTable::ReleaseAllReferences(asIScriptEngine * /*engine*/)
{
	// We're being told to release all references in
	// order to break circular references for dead objects
	DeleteAll();
}

CScriptTable &CScriptTable::operator =(const CScriptTable &other)
{
	// Clear everything we had before
	DeleteAll();

	// Do a shallow copy of the dictionary
	tableMap_t::const_iterator it;
	for( it = other.dict.begin(); it != other.dict.end(); it++ )
	{
		if( it->second.m_typeId & asTYPEID_OBJHANDLE )
			Set(it->first, (void*)const_cast<void**>(&it->second.m_valueObj), it->second.m_typeId);
		else if( it->second.m_typeId & asTYPEID_MASK_OBJECT )
			Set(it->first, (void*)it->second.m_valueObj, it->second.m_typeId);
		else
			Set(it->first, (void*)const_cast<asINT64*>(&it->second.m_valueInt), it->second.m_typeId);
	}

	return *this;
}

CScriptTableValue *CScriptTable::operator[](const tableKey_t &key)
{
	// Return the existing value if it exists, else insert an empty value
	CScriptTableValue &val = dict[key];
	
	// Ensure the dictionary value has the engine pointer set (it will be null if newly created in above operation)
	if (val.m_engine == 0)
		val.m_engine = engine;

	return &val;
}

const CScriptTableValue *CScriptTable::operator[](const tableKey_t &key) const
{
	// Return the existing value if it exists
	tableMap_t::const_iterator it;
	it = dict.find(key);
	if( it != dict.end() )
		return &it->second;

	// Else raise an exception
	asIScriptContext *ctx = asGetActiveContext();
	if( ctx )
		ctx->SetException("Invalid access to non-existing value");

	return 0;
}

void CScriptTable::Set(const tableKey_t &key, void *value, int typeId)
{
	tableMap_t::iterator it;
	it = dict.find(key);
	if (it == dict.end())
	{
		it = dict.insert(tableMap_t::value_type(key, CScriptTableValue(engine))).first;
		iterGuard++;
	}

	it->second.Set(value, typeId);
}

// This overloaded method is implemented so that all integer and
// unsigned integers types will be stored in the dictionary as int64
// through implicit conversions. This simplifies the management of the
// numeric types when the script retrieves the stored value using a
// different type.
void CScriptTable::Set(const tableKey_t &key, const asINT64 &value)
{
	Set(key, const_cast<asINT64*>(&value), asTYPEID_INT64);
}

// This overloaded method is implemented so that all floating point types
// will be stored in the dictionary as double through implicit conversions.
// This simplifies the management of the numeric types when the script
// retrieves the stored value using a different type.
void CScriptTable::Set(const tableKey_t &key, const double &value)
{
	Set(key, const_cast<double*>(&value), asTYPEID_DOUBLE);
}

// Returns true if the value was successfully retrieved
bool CScriptTable::Get(const tableKey_t &key, void *value, int typeId) const
{
	tableMap_t::const_iterator it;
	it = dict.find(key);
	if( it != dict.end() )
		return it->second.Get(value, typeId);

	// AngelScript has already initialized the value with a default value,
	// so we don't have to do anything if we don't find the element, or if
	// the element is incompatible with the requested type.

	return false;
}

// Returns the type id of the stored value
int CScriptTable::GetTypeId(const tableKey_t &key) const
{
	tableMap_t::const_iterator it;
	it = dict.find(key);
	if( it != dict.end() )
		return it->second.m_typeId;

	return -1;
}

bool CScriptTable::Get(const tableKey_t &key, asINT64 &value) const
{
	return Get(key, &value, asTYPEID_INT64);
}

bool CScriptTable::Get(const tableKey_t &key, double &value) const
{
	return Get(key, &value, asTYPEID_DOUBLE);
}

bool CScriptTable::Exists(const tableKey_t &key) const
{
	tableMap_t::const_iterator it;
	it = dict.find(key);
	if( it != dict.end() )
		return true;

	return false;
}

bool CScriptTable::IsEmpty() const
{
	if( dict.size() == 0 )
		return true;

	return false;
}

asUINT CScriptTable::GetSize() const
{
	return asUINT(dict.size());
}

bool CScriptTable::Delete(const tableKey_t &key)
{
	tableMap_t::iterator it;
	it = dict.find(key);
	if( it != dict.end() )
	{
		it->second.FreeValue();
		dict.erase(it);
		iterGuard++;
		return true;
	}

	return false;
}

void CScriptTable::DeleteAll()
{
	tableMap_t::iterator it;
	for( it = dict.begin(); it != dict.end(); it++ )
		it->second.FreeValue();

	dict.clear();
	iterGuard++;
}

CScriptArray* CScriptTable::GetKeys() const
{
	// Retrieve the object type for the array<string> from the cache
	STableCache *cache = reinterpret_cast<STableCache*>(engine->GetUserData(TABLE_CACHE));
	asITypeInfo *ti = cache->arrayType;

	// Create the array object
	CScriptArray *array = CScriptArray::Create(ti, asUINT(dict.size()));
	long current = -1;
	tableMap_t::const_iterator it;
	for( it = dict.begin(); it != dict.end(); it++ )
	{
		current++;
		*(tableKey_t*)array->At(current) = it->first;
	}

	return array;
}

//--------------------------------------------------------------------------
// Generic wrappers

void ScriptTableFactory_Generic(asIScriptGeneric *gen)
{
	*(CScriptTable**)gen->GetAddressOfReturnLocation() = CScriptTable::Create(gen->GetEngine());
}

void ScriptTableListFactory_Generic(asIScriptGeneric *gen)
{
	asBYTE *buffer = (asBYTE*)gen->GetArgAddress(0);
	*(CScriptTable**)gen->GetAddressOfReturnLocation() = CScriptTable::Create(buffer);
}

void ScriptTableAddRef_Generic(asIScriptGeneric *gen)
{
	CScriptTable *dict = (CScriptTable*)gen->GetObject();
	dict->AddRef();
}

void ScriptTableRelease_Generic(asIScriptGeneric *gen)
{
	CScriptTable *dict = (CScriptTable*)gen->GetObject();
	dict->Release();
}

void ScriptTableAssign_Generic(asIScriptGeneric *gen)
{
	CScriptTable *dict = (CScriptTable*)gen->GetObject();
	CScriptTable *other = *(CScriptTable**)gen->GetAddressOfArg(0);
	*dict = *other;
	*(CScriptTable**)gen->GetAddressOfReturnLocation() = dict;
}

void ScriptTableSet_Generic(asIScriptGeneric *gen)
{
	CScriptTable *dict = (CScriptTable*)gen->GetObject();
	tableKey_t *key = *(tableKey_t**)gen->GetAddressOfArg(0);
	void *ref = *(void**)gen->GetAddressOfArg(1);
	int typeId = gen->GetArgTypeId(1);
	dict->Set(*key, ref, typeId);
}

void ScriptTableSetInt_Generic(asIScriptGeneric *gen)
{
	CScriptTable *dict = (CScriptTable*)gen->GetObject();
	tableKey_t *key = *(tableKey_t**)gen->GetAddressOfArg(0);
	void *ref = *(void**)gen->GetAddressOfArg(1);
	dict->Set(*key, *(asINT64*)ref);
}

void ScriptTableSetFlt_Generic(asIScriptGeneric *gen)
{
	CScriptTable *dict = (CScriptTable*)gen->GetObject();
	tableKey_t *key = *(tableKey_t**)gen->GetAddressOfArg(0);
	void *ref = *(void**)gen->GetAddressOfArg(1);
	dict->Set(*key, *(double*)ref);
}

void ScriptTableGet_Generic(asIScriptGeneric *gen)
{
	CScriptTable *dict = (CScriptTable*)gen->GetObject();
	tableKey_t *key = *(tableKey_t**)gen->GetAddressOfArg(0);
	void *ref = *(void**)gen->GetAddressOfArg(1);
	int typeId = gen->GetArgTypeId(1);
	*(bool*)gen->GetAddressOfReturnLocation() = dict->Get(*key, ref, typeId);
}

void ScriptTableGetInt_Generic(asIScriptGeneric *gen)
{
	CScriptTable *dict = (CScriptTable*)gen->GetObject();
	tableKey_t *key = *(tableKey_t**)gen->GetAddressOfArg(0);
	void *ref = *(void**)gen->GetAddressOfArg(1);
	*(bool*)gen->GetAddressOfReturnLocation() = dict->Get(*key, *(asINT64*)ref);
}

void ScriptTableGetFlt_Generic(asIScriptGeneric *gen)
{
	CScriptTable *dict = (CScriptTable*)gen->GetObject();
	tableKey_t *key = *(tableKey_t**)gen->GetAddressOfArg(0);
	void *ref = *(void**)gen->GetAddressOfArg(1);
	*(bool*)gen->GetAddressOfReturnLocation() = dict->Get(*key, *(double*)ref);
}

void ScriptTableExists_Generic(asIScriptGeneric *gen)
{
	CScriptTable *dict = (CScriptTable*)gen->GetObject();
	tableKey_t *key = *(tableKey_t**)gen->GetAddressOfArg(0);
	bool ret = dict->Exists(*key);
	*(bool*)gen->GetAddressOfReturnLocation() = ret;
}

void ScriptTableIsEmpty_Generic(asIScriptGeneric *gen)
{
	CScriptTable *dict = (CScriptTable*)gen->GetObject();
	bool ret = dict->IsEmpty();
	*(bool*)gen->GetAddressOfReturnLocation() = ret;
}

void ScriptTableGetSize_Generic(asIScriptGeneric *gen)
{
	CScriptTable *dict = (CScriptTable*)gen->GetObject();
	asUINT ret = dict->GetSize();
	*(asUINT*)gen->GetAddressOfReturnLocation() = ret;
}

void ScriptTableDelete_Generic(asIScriptGeneric *gen)
{
	CScriptTable *dict = (CScriptTable*)gen->GetObject();
	tableKey_t *key = *(tableKey_t**)gen->GetAddressOfArg(0);
	*(bool*)gen->GetAddressOfReturnLocation() = dict->Delete(*key);
}

void ScriptTableDeleteAll_Generic(asIScriptGeneric *gen)
{
	CScriptTable *dict = (CScriptTable*)gen->GetObject();
	dict->DeleteAll();
}

static void ScriptTableGetRefCount_Generic(asIScriptGeneric *gen)
{
	CScriptTable *self = (CScriptTable*)gen->GetObject();
	*(int*)gen->GetAddressOfReturnLocation() = self->GetRefCount();
}

static void ScriptTableSetGCFlag_Generic(asIScriptGeneric *gen)
{
	CScriptTable *self = (CScriptTable*)gen->GetObject();
	self->SetGCFlag();
}

static void ScriptTableGetGCFlag_Generic(asIScriptGeneric *gen)
{
	CScriptTable *self = (CScriptTable*)gen->GetObject();
	*(bool*)gen->GetAddressOfReturnLocation() = self->GetGCFlag();
}

static void ScriptTableEnumReferences_Generic(asIScriptGeneric *gen)
{
	CScriptTable *self = (CScriptTable*)gen->GetObject();
	asIScriptEngine *engine = *(asIScriptEngine**)gen->GetAddressOfArg(0);
	self->EnumReferences(engine);
}

static void ScriptTableReleaseAllReferences_Generic(asIScriptGeneric *gen)
{
	CScriptTable *self = (CScriptTable*)gen->GetObject();
	asIScriptEngine *engine = *(asIScriptEngine**)gen->GetAddressOfArg(0);
	self->ReleaseAllReferences(engine);
}

static void CScriptTableGetKeys_Generic(asIScriptGeneric *gen)
{
	CScriptTable *self = (CScriptTable*)gen->GetObject();
	*(CScriptArray**)gen->GetAddressOfReturnLocation() = self->GetKeys();
}

static void CScriptTable_opIndex_Generic(asIScriptGeneric *gen)
{
	CScriptTable *self = (CScriptTable*)gen->GetObject();
	tableKey_t *key = *(tableKey_t**)gen->GetAddressOfArg(0);
	*(CScriptTableValue**)gen->GetAddressOfReturnLocation() = self->operator[](*key);
}

static void CScriptTable_opIndex_const_Generic(asIScriptGeneric *gen)
{
	const CScriptTable *self = (const CScriptTable*)gen->GetObject();
	tableKey_t *key = *(tableKey_t**)gen->GetAddressOfArg(0);
	*(const CScriptTableValue**)gen->GetAddressOfReturnLocation() = self->operator[](*key);
}


//-------------------------------------------------------------------------
// CScriptTableValue

CScriptTableValue::CScriptTableValue(asIScriptEngine *engine, void *value, int typeId)
{
	m_valueObj = 0;
	m_typeId   = 0;

	// Don't increase the reference count, since the engine anyway holds a pointer to the owning dictionary in the GC
	// TODO: If the dictionaryValue is used as a standalone object, then it may be necessary to increase refcount in the engine
	m_engine   = engine;

	Set(value, typeId);
}

CScriptTableValue::~CScriptTableValue()
{
	FreeValue();
}

void CScriptTableValue::FreeValue()
{
	// If it is a handle or a ref counted object, call release
	if( m_typeId & asTYPEID_MASK_OBJECT )
	{
		// Let the engine release the object
		m_engine->ReleaseScriptObject(m_valueObj, m_engine->GetTypeInfoById(m_typeId));
		m_valueObj = 0;
		m_typeId = 0;
	}

	// For primitives, there's nothing to do
}


void CScriptTableValue::ReleaseReferences(asIScriptEngine*)
{
	FreeValue();
}

void CScriptTableValue::EnumReferences(asIScriptEngine *inEngine)
{
	assert(inEngine == m_engine);

	// If we're holding a reference, we'll notify the garbage collector of it
	if (m_valueObj)
		inEngine->GCEnumCallback(m_valueObj);

	// The object type itself is also garbage collected
	if (m_typeId)
		inEngine->GCEnumCallback(inEngine->GetTypeInfoById(m_typeId));
}

void CScriptTableValue::Set(void *value, int typeId)
{
	FreeValue();

	m_typeId = typeId;
	if( typeId & asTYPEID_OBJHANDLE )
	{
		// We're receiving a reference to the handle, so we need to dereference it
		m_valueObj = *(void**)value;
		m_engine->AddRefScriptObject(m_valueObj, m_engine->GetTypeInfoById(typeId));
	}
	else if( typeId & asTYPEID_MASK_OBJECT )
	{
		// Create a copy of the object
		m_valueObj = m_engine->CreateScriptObjectCopy(value, m_engine->GetTypeInfoById(typeId));
		if( m_valueObj == 0 )
		{
			asIScriptContext *ctx = asGetActiveContext();
			if( ctx )
				ctx->SetException("Cannot create copy of object");
		}
	}
	else
	{
		// Copy the primitive value
		// We receive a pointer to the value.
		int size = m_engine->GetSizeOfPrimitiveType(typeId);
		memcpy(&m_valueInt, value, size);
	}
}

void CScriptTableValue::Set(CScriptTableValue &value)
{
	assert(m_engine == value.m_engine);
	if( value.m_typeId & asTYPEID_OBJHANDLE )
		Set((void*)&value.m_valueObj, value.m_typeId);
	else if( value.m_typeId & asTYPEID_MASK_OBJECT )
		Set((void*)value.m_valueObj, value.m_typeId);
	else
		Set((void*)&value.m_valueInt, value.m_typeId);
}

// This overloaded method is implemented so that all integer and
// unsigned integers types will be stored in the dictionary as int64
// through implicit conversions. This simplifies the management of the
// numeric types when the script retrieves the stored value using a
// different type.
void CScriptTableValue::Set(const asINT64 &value)
{
	Set(const_cast<asINT64*>(&value), asTYPEID_INT64);
}

// This overloaded method is implemented so that all floating point types
// will be stored in the dictionary as double through implicit conversions.
// This simplifies the management of the numeric types when the script
// retrieves the stored value using a different type.
void CScriptTableValue::Set(const double &value)
{
	Set(const_cast<double*>(&value), asTYPEID_DOUBLE);
}

bool CScriptTableValue::Get(void *value, int typeId) const
{
	// Return the value
	if( typeId & asTYPEID_OBJHANDLE )
	{
		// A handle can be retrieved if the stored type is a handle of same or compatible type
		// or if the stored type is an object that implements the interface that the handle refer to.
		if( (m_typeId & asTYPEID_MASK_OBJECT) )
		{
			// Don't allow the get if the stored handle is to a const, but the desired handle is not
			if( (m_typeId & asTYPEID_HANDLETOCONST) && !(typeId & asTYPEID_HANDLETOCONST) )
				return false;

			// RefCastObject will increment the refcount if successful
			m_engine->RefCastObject(m_valueObj, m_engine->GetTypeInfoById(m_typeId), m_engine->GetTypeInfoById(typeId), reinterpret_cast<void**>(value));

			return true;
		}
	}
	else if( typeId & asTYPEID_MASK_OBJECT )
	{
		// Verify that the copy can be made
		bool isCompatible = false;

		// Allow a handle to be value assigned if the wanted type is not a handle
		if( (m_typeId & ~(asTYPEID_OBJHANDLE | asTYPEID_HANDLETOCONST) ) == typeId && m_valueObj != 0 )
			isCompatible = true;

		// Copy the object into the given reference
		if( isCompatible )
		{
			m_engine->AssignScriptObject(value, m_valueObj, m_engine->GetTypeInfoById(typeId));

			return true;
		}
	}
	else
	{
		if( m_typeId == typeId )
		{
			int size = m_engine->GetSizeOfPrimitiveType(typeId);
			memcpy(value, &m_valueInt, size);
			return true;
		}

		// We know all numbers are stored as either int64 or double, since we register overloaded functions for those
		// Only bool and enums needs to be treated separately
		if( typeId == asTYPEID_DOUBLE )
		{
			if( m_typeId == asTYPEID_INT64 )
				*(double*)value = double(m_valueInt);
			else if (m_typeId == asTYPEID_BOOL)
			{
				// Use memcpy instead of type cast to make sure the code is endianess agnostic
				char localValue;
				memcpy(&localValue, &m_valueInt, sizeof(char));
				*(double*)value = localValue ? 1.0 : 0.0;
			}
			else if (m_typeId > asTYPEID_DOUBLE && (m_typeId & asTYPEID_MASK_OBJECT) == 0)
			{
				// Use memcpy instead of type cast to make sure the code is endianess agnostic
				int localValue;
				memcpy(&localValue, &m_valueInt, sizeof(int));
				*(double*)value = double(localValue); // enums are 32bit
			}
			else
			{
				// The stored type is an object
				// TODO: Check if the object has a conversion operator to a primitive value
				*(double*)value = 0;
				return false;
			}
			return true;
		}
		else if( typeId == asTYPEID_INT64 )
		{
			if( m_typeId == asTYPEID_DOUBLE )
				*(asINT64*)value = asINT64(m_valueFlt);
			else if (m_typeId == asTYPEID_BOOL)
			{
				// Use memcpy instead of type cast to make sure the code is endianess agnostic
				char localValue;
				memcpy(&localValue, &m_valueInt, sizeof(char));
				*(asINT64*)value = localValue ? 1 : 0;
			}
			else if (m_typeId > asTYPEID_DOUBLE && (m_typeId & asTYPEID_MASK_OBJECT) == 0)
			{
				// Use memcpy instead of type cast to make sure the code is endianess agnostic
				int localValue;
				memcpy(&localValue, &m_valueInt, sizeof(int));
				*(asINT64*)value = localValue; // enums are 32bit
			}
			else
			{
				// The stored type is an object
				// TODO: Check if the object has a conversion operator to a primitive value
				*(asINT64*)value = 0;
				return false;
			}
			return true;
		}
		else if( typeId > asTYPEID_DOUBLE && (m_typeId & asTYPEID_MASK_OBJECT) == 0 )
		{
			// The desired type is an enum. These are always 32bit integers
			if( m_typeId == asTYPEID_DOUBLE )
				*(int*)value = int(m_valueFlt);
			else if( m_typeId == asTYPEID_INT64 )
				*(int*)value = int(m_valueInt);
			else if (m_typeId == asTYPEID_BOOL)
			{
				// Use memcpy instead of type cast to make sure the code is endianess agnostic
				char localValue;
				memcpy(&localValue, &m_valueInt, sizeof(char));
				*(int*)value = localValue ? 1 : 0;
			}
			else if (m_typeId > asTYPEID_DOUBLE && (m_typeId & asTYPEID_MASK_OBJECT) == 0)
			{
				// Use memcpy instead of type cast to make sure the code is endianess agnostic
				int localValue;
				memcpy(&localValue, &m_valueInt, sizeof(int));
				*(int*)value = localValue; // enums are 32bit
			}
			else
			{
				// The stored type is an object
				// TODO: Check if the object has a conversion operator to a primitive value
				*(int*)value = 0;
				return false;
			}
			return true;
		}
		else if( typeId == asTYPEID_BOOL )
		{
			if (m_typeId & asTYPEID_OBJHANDLE)
			{
				// TODO: Check if the object has a conversion operator to a primitive value
				*(bool*)value = m_valueObj ? true : false;
			}
			else if( m_typeId & asTYPEID_MASK_OBJECT )
			{
				// TODO: Check if the object has a conversion operator to a primitive value
				*(bool*)value = true;
			}
			else
			{
				// Compare only the bytes that were actually set
				asQWORD zero = 0;
				int size = m_engine->GetSizeOfPrimitiveType(m_typeId);
				*(bool*)value = memcmp(&m_valueInt, &zero, size) == 0 ? false : true;
			}
			return true;
		}
	}

	// It was not possible to retrieve the value using the desired typeId
	return false;
}

const void * CScriptTableValue::GetAddressOfValue() const
{
	if( (m_typeId & asTYPEID_MASK_OBJECT) && !(m_typeId & asTYPEID_OBJHANDLE) )
	{
		// Return the address to the object directly
		return m_valueObj;
	}

	// Return the address of the primitive or the pointer to the object
	return reinterpret_cast<const void*>(&m_valueObj);
}

bool CScriptTableValue::Get(asINT64 &value) const
{
	return Get(&value, asTYPEID_INT64);
}

bool CScriptTableValue::Get(double &value) const
{
	return Get(&value, asTYPEID_DOUBLE);
}

int CScriptTableValue::GetTypeId() const
{
	return m_typeId;
}

static void CScriptTableValue_Destruct(CScriptTableValue *obj)
{
	obj->~CScriptTableValue();
}

static CScriptTableValue &CScriptTableValue_opAssign(void *ref, int typeId, CScriptTableValue *obj)
{
	obj->Set(ref, typeId);
	return *obj;
}

static CScriptTableValue &CScriptTableValue_opAssign(const CScriptTableValue &other, CScriptTableValue *obj)
{
	obj->Set(const_cast<CScriptTableValue&>(other));
	return *obj;
}

static CScriptTableValue &CScriptTableValue_opAssign(double val, CScriptTableValue *obj)
{
	return CScriptTableValue_opAssign(&val, asTYPEID_DOUBLE, obj);
}

static CScriptTableValue &CScriptTableValue_opAssign(asINT64 val, CScriptTableValue *obj)
{
	return CScriptTableValue_opAssign(&val, asTYPEID_INT64, obj);
}

static void CScriptTableValue_opCast(void *ref, int typeId, CScriptTableValue *obj)
{
	obj->Get(ref, typeId);
}

static asINT64 CScriptTableValue_opConvInt(CScriptTableValue *obj)
{
	asINT64 value;
	CScriptTableValue_opCast(&value, asTYPEID_INT64, obj);
	return value;
}

static double CScriptTableValue_opConvDouble(CScriptTableValue *obj)
{
	double value;
	CScriptTableValue_opCast(&value, asTYPEID_DOUBLE, obj);
	return value;
}

//-------------------------------------------------------------------
// generic wrapper for CScriptTableValue

static void CScriptTableValue_opConvDouble_Generic(asIScriptGeneric *gen)
{
	CScriptTableValue *self = (CScriptTableValue*)gen->GetObject();
	double value;
	self->Get(value);
	*(double*)gen->GetAddressOfReturnLocation() = value;
}

static void CScriptTableValue_opConvInt_Generic(asIScriptGeneric *gen)
{
	CScriptTableValue *self = (CScriptTableValue*)gen->GetObject();
	asINT64 value;
	self->Get(value);
	*(asINT64*)gen->GetAddressOfReturnLocation() = value;
}

static void CScriptTableValue_opCast_Generic(asIScriptGeneric *gen)
{
	CScriptTableValue *self = (CScriptTableValue*)gen->GetObject();
	self->Get(gen->GetArgAddress(0), gen->GetArgTypeId(0));
}

static void CScriptTableValue_opAssign_int64_Generic(asIScriptGeneric *gen)
{
	CScriptTableValue *self = (CScriptTableValue*)gen->GetObject();
	*(CScriptTableValue**)gen->GetAddressOfReturnLocation() = &CScriptTableValue_opAssign((asINT64)gen->GetArgQWord(0), self);
}

static void CScriptTableValue_opAssign_double_Generic(asIScriptGeneric *gen)
{
	CScriptTableValue *self = (CScriptTableValue*)gen->GetObject();
	*(CScriptTableValue**)gen->GetAddressOfReturnLocation() = &CScriptTableValue_opAssign(gen->GetArgDouble(0), self);
}

static void CScriptTableValue_opAssign_Generic(asIScriptGeneric *gen)
{
	CScriptTableValue *self = (CScriptTableValue*)gen->GetObject();
	*(CScriptTableValue**)gen->GetAddressOfReturnLocation() = &CScriptTableValue_opAssign(gen->GetArgAddress(0), gen->GetArgTypeId(0), self);
}

static void CScriptTableValue_opCopyAssign_Generic(asIScriptGeneric *gen)
{
	CScriptTableValue *self = (CScriptTableValue*)gen->GetObject();
	*(CScriptTableValue**)gen->GetAddressOfReturnLocation() = &CScriptTableValue_opAssign(*reinterpret_cast<CScriptTableValue*>(gen->GetArgAddress(0)), self);
}

static void CScriptTableValue_Construct_Generic(asIScriptGeneric *gen)
{
	CScriptTableValue *self = (CScriptTableValue*)gen->GetObject();
	new(self) CScriptTableValue(gen->GetEngine());
}

static void CScriptTableValue_Destruct_Generic(asIScriptGeneric *gen)
{
	CScriptTableValue *self = (CScriptTableValue*)gen->GetObject();
	CScriptTableValue_Destruct(self);
}

static void CScriptTableValue_EnumReferences_Generic(asIScriptGeneric *gen)
{
	CScriptTableValue *self = (CScriptTableValue*)gen->GetObject();
	self->EnumReferences(gen->GetEngine());
}

static void CScriptTableValue_ReleaseReferences_Generic(asIScriptGeneric *gen)
{
	CScriptTableValue *self = (CScriptTableValue*)gen->GetObject();
	self->ReleaseReferences(gen->GetEngine());
}

//----------------------------------------------------------------------------
// Foreach support
CScriptTable::CScriptTableIter::CScriptTableIter(const CScriptTable* dict) : iter(dict->begin()), refCount(1), iterGuard(dict->iterGuard) {}
CScriptTable::CScriptTableIter::~CScriptTableIter() {}

void CScriptTable::CScriptTableIter::AddRef() const
{
	asAtomicInc(refCount);
}

void CScriptTable::CScriptTableIter::Release() const
{
	if (asAtomicDec(refCount) == 0)
	{
		this->~CScriptTableIter();
		asFreeMem(const_cast<CScriptTableIter*>(this));
	}
}

CScriptTable::CScriptTableIter* CScriptTable::opForBegin() const
{
	// Use the custom memory routine from AngelScript to allow application to better control how much memory is used
	CScriptTable::CScriptTableIter* iter = (CScriptTable::CScriptTableIter*)asAllocMem(sizeof(CScriptTable::CScriptTableIter));
	new(iter) CScriptTable::CScriptTableIter(this);
	return iter;
}

bool CScriptTable::opForEnd(const CScriptTable::CScriptTableIter& iter) const
{
	if (iter.iterGuard != iterGuard)
		return true;

	if (iter.iter == end())
		return true;

	return false;
}

CScriptTable::CScriptTableIter* CScriptTable::opForNext(CScriptTable::CScriptTableIter& iter) const
{
	if (iter.iterGuard != iterGuard)
		iter.iter = end();
	else
		++iter.iter;
	return &iter;
}

const CScriptTableValue& CScriptTable::opForValue0(const CScriptTable::CScriptTableIter& iter) const
{
	return iter.iter.m_it->second;
}

const tableKey_t& CScriptTable::opForValue1(const CScriptTable::CScriptTableIter& iter) const
{
	return iter.iter.m_it->first;
}

void ScriptTableIterAddRef_Generic(asIScriptGeneric* gen)
{
	CScriptTable::CScriptTableIter* iter = (CScriptTable::CScriptTableIter*)gen->GetObject();
	iter->AddRef();
}

void ScriptTableIterRelease_Generic(asIScriptGeneric* gen)
{
	CScriptTable::CScriptTableIter* iter = (CScriptTable::CScriptTableIter*)gen->GetObject();
	iter->Release();
}

void ScriptTable_opForBegin_Generic(asIScriptGeneric* gen)
{
	CScriptTable* dict = (CScriptTable*)gen->GetObject();
	*(CScriptTable::CScriptTableIter**)gen->GetAddressOfReturnLocation() = dict->opForBegin();
}

void ScriptTable_opForEnd_Generic(asIScriptGeneric* gen)
{
	CScriptTable* dict = (CScriptTable*)gen->GetObject();
	CScriptTable::CScriptTableIter* iter = *(CScriptTable::CScriptTableIter**)gen->GetAddressOfArg(0);
	*(bool*)gen->GetAddressOfReturnLocation() = dict->opForEnd(*iter);
}

void ScriptTable_opForNext_Generic(asIScriptGeneric* gen)
{
	CScriptTable* dict = (CScriptTable*)gen->GetObject();
	CScriptTable::CScriptTableIter* iter = *(CScriptTable::CScriptTableIter**)gen->GetAddressOfArg(0);
	*(CScriptTable::CScriptTableIter**)gen->GetAddressOfReturnLocation() = dict->opForNext(*iter);
}

void ScriptTable_opForValue0_Generic(asIScriptGeneric* gen)
{
	CScriptTable* dict = (CScriptTable*)gen->GetObject();
	CScriptTable::CScriptTableIter* iter = *(CScriptTable::CScriptTableIter**)gen->GetAddressOfArg(0);
	*reinterpret_cast<const CScriptTableValue**>(gen->GetAddressOfReturnLocation()) = &dict->opForValue0(*iter);
}

void ScriptTable_opForValue1_Generic(asIScriptGeneric* gen)
{
	CScriptTable* dict = (CScriptTable*)gen->GetObject();
	CScriptTable::CScriptTableIter* iter = *(CScriptTable::CScriptTableIter**)gen->GetAddressOfArg(0);
	*reinterpret_cast<const tableKey_t**>(gen->GetAddressOfReturnLocation()) = &dict->opForValue1(*iter);
}

//------------------------------------------------------------------
// Iterator implementation

CScriptTable::CIterator CScriptTable::begin() const
{
	return CIterator(*this, dict.begin());
}

CScriptTable::CIterator CScriptTable::end() const
{
	return CIterator(*this, dict.end());
}

CScriptTable::CIterator CScriptTable::find(const tableKey_t& key) const
{
	return CIterator(*this, dict.find(key));
}

CScriptTable::CIterator::CIterator(
	const CScriptTable& dict,
	tableMap_t::const_iterator it)
	: m_it(it), m_dict(dict)
{
}

void CScriptTable::CIterator::operator++()
{
	++m_it;
}

void CScriptTable::CIterator::operator++(int)
{
	++m_it;

	// Normally the post increment would return a copy of the object with the original state,
	// but it is rarely used so we skip this extra copy to avoid unnecessary overhead
}

CScriptTable::CIterator& CScriptTable::CIterator::operator*()
{
	return *this;
}

bool CScriptTable::CIterator::operator==(const CIterator& other) const
{
	return m_it == other.m_it;
}

bool CScriptTable::CIterator::operator!=(const CIterator& other) const
{
	return m_it != other.m_it;
}

const tableKey_t& CScriptTable::CIterator::GetKey() const
{
	return m_it->first;
}

int CScriptTable::CIterator::GetTypeId() const
{
	return m_it->second.m_typeId;
}

bool CScriptTable::CIterator::GetValue(asINT64& value) const
{
	return m_it->second.Get(&value, asTYPEID_INT64);
}

bool CScriptTable::CIterator::GetValue(double& value) const
{
	return m_it->second.Get(&value, asTYPEID_DOUBLE);
}

bool CScriptTable::CIterator::GetValue(void* value, int typeId) const
{
	return m_it->second.Get(value, typeId);
}

const void* CScriptTable::CIterator::GetAddressOfValue() const
{
	return m_it->second.GetAddressOfValue();
}

//--------------------------------------------------------------------------
// Register the type

void RegisterScriptTable(asIScriptEngine *engine)
{
	if( strstr(asGetLibraryOptions(), "AS_MAX_PORTABILITY") )
		RegisterScriptTable_Generic(engine);
	else
		RegisterScriptTable_Native(engine);
}

void RegisterScriptTable_Native(asIScriptEngine *engine)
{
	int r;

	// The array<string> type must be available
	assert( engine->GetTypeInfoByDecl("array<uint64>") );

#if AS_CAN_USE_CPP11
	// With C++11 it is possible to use asGetTypeTraits to automatically determine the correct flags that represents the C++ class
	r = engine->RegisterObjectType("tableValue", sizeof(CScriptTableValue), asOBJ_VALUE | asOBJ_ASHANDLE | asOBJ_GC | asGetTypeTraits<CScriptTableValue>()); assert( r >= 0 );
#else
	r = engine->RegisterObjectType("tableValue", sizeof(CScriptTableValue), asOBJ_VALUE | asOBJ_ASHANDLE | asOBJ_GC | asOBJ_APP_CLASS_CD); assert( r >= 0 );
#endif
	r = engine->RegisterObjectBehaviour("tableValue", asBEHAVE_CONSTRUCT, "void f()", asFUNCTION(CScriptTableValue_Construct_Generic), asCALL_GENERIC); assert(r >= 0);
	r = engine->RegisterObjectBehaviour("tableValue", asBEHAVE_DESTRUCT, "void f()", asFUNCTION(CScriptTableValue_Destruct), asCALL_CDECL_OBJLAST); assert( r >= 0 );
	r = engine->RegisterObjectBehaviour("tableValue", asBEHAVE_ENUMREFS, "void f(int&in)", asMETHOD(CScriptTableValue, EnumReferences), asCALL_THISCALL); assert(r >= 0);
	r = engine->RegisterObjectBehaviour("tableValue", asBEHAVE_RELEASEREFS, "void f(int&in)", asMETHOD(CScriptTableValue, ReleaseReferences), asCALL_THISCALL); assert(r >= 0);
	r = engine->RegisterObjectMethod("tableValue", "tableValue &opAssign(const tableValue &in)", asFUNCTIONPR(CScriptTableValue_opAssign, (const CScriptTableValue &, CScriptTableValue *), CScriptTableValue &), asCALL_CDECL_OBJLAST); assert( r >= 0 );
	r = engine->RegisterObjectMethod("tableValue", "tableValue &opHndlAssign(const ?&in)", asFUNCTIONPR(CScriptTableValue_opAssign, (void *, int, CScriptTableValue*), CScriptTableValue &), asCALL_CDECL_OBJLAST); assert( r >= 0 );
	r = engine->RegisterObjectMethod("tableValue", "tableValue &opHndlAssign(const tableValue &in)", asFUNCTIONPR(CScriptTableValue_opAssign, (const CScriptTableValue &, CScriptTableValue *), CScriptTableValue &), asCALL_CDECL_OBJLAST); assert(r >= 0);
	r = engine->RegisterObjectMethod("tableValue", "tableValue &opAssign(const ?&in)", asFUNCTIONPR(CScriptTableValue_opAssign, (void *, int, CScriptTableValue*), CScriptTableValue &), asCALL_CDECL_OBJLAST); assert( r >= 0 );
	r = engine->RegisterObjectMethod("tableValue", "tableValue &opAssign(double)", asFUNCTIONPR(CScriptTableValue_opAssign, (double, CScriptTableValue*), CScriptTableValue &), asCALL_CDECL_OBJLAST); assert( r >= 0 );
	r = engine->RegisterObjectMethod("tableValue", "tableValue &opAssign(int64)", asFUNCTIONPR(CScriptTableValue_opAssign, (asINT64, CScriptTableValue*), CScriptTableValue &), asCALL_CDECL_OBJLAST); assert( r >= 0 );
	r = engine->RegisterObjectMethod("tableValue", "void opCast(?&out)", asFUNCTIONPR(CScriptTableValue_opCast, (void *, int, CScriptTableValue*), void), asCALL_CDECL_OBJLAST); assert( r >= 0 );
	r = engine->RegisterObjectMethod("tableValue", "void opConv(?&out)", asFUNCTIONPR(CScriptTableValue_opCast, (void *, int, CScriptTableValue*), void), asCALL_CDECL_OBJLAST); assert( r >= 0 );
	r = engine->RegisterObjectMethod("tableValue", "int64 opConv()", asFUNCTIONPR(CScriptTableValue_opConvInt, (CScriptTableValue*), asINT64), asCALL_CDECL_OBJLAST); assert( r >= 0 );
	r = engine->RegisterObjectMethod("tableValue", "double opConv()", asFUNCTIONPR(CScriptTableValue_opConvDouble, (CScriptTableValue*), double), asCALL_CDECL_OBJLAST); assert( r >= 0 );

	r = engine->RegisterObjectType("table", sizeof(CScriptTable), asOBJ_REF | asOBJ_GC); assert( r >= 0 );
	// Use the generic interface to construct the object since we need the engine pointer, we could also have retrieved the engine pointer from the active context
	r = engine->RegisterObjectBehaviour("table", asBEHAVE_FACTORY, "table@ f()", asFUNCTION(ScriptTableFactory_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectBehaviour("table", asBEHAVE_LIST_FACTORY, "table @f(int &in) {repeat {uint64, ?}}", asFUNCTION(ScriptTableListFactory_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectBehaviour("table", asBEHAVE_ADDREF, "void f()", asMETHOD(CScriptTable,AddRef), asCALL_THISCALL); assert( r >= 0 );
	r = engine->RegisterObjectBehaviour("table", asBEHAVE_RELEASE, "void f()", asMETHOD(CScriptTable,Release), asCALL_THISCALL); assert( r >= 0 );

	r = engine->RegisterObjectMethod("table", "table &opAssign(const table &in)", asMETHODPR(CScriptTable, operator=, (const CScriptTable &), CScriptTable&), asCALL_THISCALL); assert( r >= 0 );

	r = engine->RegisterObjectMethod("table", "void set(const uint64 &in, const ?&in)", asMETHODPR(CScriptTable,Set,(const tableKey_t&,void*,int),void), asCALL_THISCALL); assert( r >= 0 );
	r = engine->RegisterObjectMethod("table", "bool get(const uint64 &in, ?&out) const", asMETHODPR(CScriptTable,Get,(const tableKey_t&,void*,int) const,bool), asCALL_THISCALL); assert( r >= 0 );

	r = engine->RegisterObjectMethod("table", "void set(const uint64 &in, const int64&in)", asMETHODPR(CScriptTable,Set,(const tableKey_t&,const asINT64&),void), asCALL_THISCALL); assert( r >= 0 );
	r = engine->RegisterObjectMethod("table", "bool get(const uint64 &in, int64&out) const", asMETHODPR(CScriptTable,Get,(const tableKey_t&,asINT64&) const,bool), asCALL_THISCALL); assert( r >= 0 );

	r = engine->RegisterObjectMethod("table", "void set(const uint64 &in, const double&in)", asMETHODPR(CScriptTable,Set,(const tableKey_t&,const double&),void), asCALL_THISCALL); assert( r >= 0 );
	r = engine->RegisterObjectMethod("table", "bool get(const uint64 &in, double&out) const", asMETHODPR(CScriptTable,Get,(const tableKey_t&,double&) const,bool), asCALL_THISCALL); assert( r >= 0 );

	r = engine->RegisterObjectMethod("table", "bool exists(const uint64 &in) const", asMETHOD(CScriptTable,Exists), asCALL_THISCALL); assert( r >= 0 );
	r = engine->RegisterObjectMethod("table", "bool isEmpty() const", asMETHOD(CScriptTable, IsEmpty), asCALL_THISCALL); assert( r >= 0 );
	r = engine->RegisterObjectMethod("table", "uint getSize() const", asMETHOD(CScriptTable, GetSize), asCALL_THISCALL); assert( r >= 0 );
	r = engine->RegisterObjectMethod("table", "bool delete(const uint64 &in)", asMETHOD(CScriptTable,Delete), asCALL_THISCALL); assert( r >= 0 );
	r = engine->RegisterObjectMethod("table", "void deleteAll()", asMETHOD(CScriptTable,DeleteAll), asCALL_THISCALL); assert( r >= 0 );

	r = engine->RegisterObjectMethod("table", "array<uint64> @getKeys() const", asMETHOD(CScriptTable,GetKeys), asCALL_THISCALL); assert( r >= 0 );

	r = engine->RegisterObjectMethod("table", "tableValue &opIndex(const uint64 &in)", asMETHODPR(CScriptTable, operator[], (const tableKey_t &), CScriptTableValue*), asCALL_THISCALL); assert( r >= 0 );
	r = engine->RegisterObjectMethod("table", "const tableValue &opIndex(const uint64 &in) const", asMETHODPR(CScriptTable, operator[], (const tableKey_t &) const, const CScriptTableValue*), asCALL_THISCALL); assert( r >= 0 );

	// Register GC behaviours
	r = engine->RegisterObjectBehaviour("table", asBEHAVE_GETREFCOUNT, "int f()", asMETHOD(CScriptTable,GetRefCount), asCALL_THISCALL); assert( r >= 0 );
	r = engine->RegisterObjectBehaviour("table", asBEHAVE_SETGCFLAG, "void f()", asMETHOD(CScriptTable,SetGCFlag), asCALL_THISCALL); assert( r >= 0 );
	r = engine->RegisterObjectBehaviour("table", asBEHAVE_GETGCFLAG, "bool f()", asMETHOD(CScriptTable,GetGCFlag), asCALL_THISCALL); assert( r >= 0 );
	r = engine->RegisterObjectBehaviour("table", asBEHAVE_ENUMREFS, "void f(int&in)", asMETHOD(CScriptTable,EnumReferences), asCALL_THISCALL); assert( r >= 0 );
	r = engine->RegisterObjectBehaviour("table", asBEHAVE_RELEASEREFS, "void f(int&in)", asMETHOD(CScriptTable,ReleaseAllReferences), asCALL_THISCALL); assert( r >= 0 );

	// Support foreach
	r = engine->RegisterObjectType("tableIter", 0, asOBJ_REF); assert(r >= 0);
	r = engine->RegisterObjectBehaviour("tableIter", asBEHAVE_ADDREF, "void f()", asMETHOD(CScriptTable::CScriptTableIter, AddRef), asCALL_THISCALL); assert(r >= 0);
	r = engine->RegisterObjectBehaviour("tableIter", asBEHAVE_RELEASE, "void f()", asMETHOD(CScriptTable::CScriptTableIter, Release), asCALL_THISCALL); assert(r >= 0);

	r = engine->RegisterObjectMethod("table", "tableIter @opForBegin() const", asMETHODPR(CScriptTable, opForBegin, () const, CScriptTable::CScriptTableIter *), asCALL_THISCALL); assert(r >= 0);
	r = engine->RegisterObjectMethod("table", "bool opForEnd(tableIter @+) const", asMETHODPR(CScriptTable, opForEnd, (const CScriptTable::CScriptTableIter&) const, bool), asCALL_THISCALL); assert(r >= 0);
	r = engine->RegisterObjectMethod("table", "tableIter @+ opForNext(tableIter @+) const", asMETHODPR(CScriptTable, opForNext, (CScriptTable::CScriptTableIter&) const, CScriptTable::CScriptTableIter*), asCALL_THISCALL); assert(r >= 0);
	r = engine->RegisterObjectMethod("table", "const tableValue &opForValue0(tableIter @+) const", asMETHODPR(CScriptTable, opForValue0, (const CScriptTable::CScriptTableIter&) const, const CScriptTableValue &), asCALL_THISCALL); assert(r >= 0);
	r = engine->RegisterObjectMethod("table", "const uint64 &opForValue1(tableIter @+) const", asMETHODPR(CScriptTable, opForValue1, (const CScriptTable::CScriptTableIter&) const, const tableKey_t&), asCALL_THISCALL); assert(r >= 0);



#if AS_USE_STLNAMES == 1
	// Same as isEmpty
	r = engine->RegisterObjectMethod("table", "bool empty() const", asMETHOD(CScriptTable, IsEmpty), asCALL_THISCALL); assert( r >= 0 );
	// Same as getSize
	r = engine->RegisterObjectMethod("table", "uint size() const", asMETHOD(CScriptTable, GetSize), asCALL_THISCALL); assert( r >= 0 );
	// Same as delete
	r = engine->RegisterObjectMethod("table", "void erase(const uint64 &in)", asMETHOD(CScriptTable,Delete), asCALL_THISCALL); assert( r >= 0 );
	// Same as deleteAll
	r = engine->RegisterObjectMethod("table", "void clear()", asMETHOD(CScriptTable,DeleteAll), asCALL_THISCALL); assert( r >= 0 );
#endif

	// Cache some things the dictionary will need at runtime
	STableCache::Setup(engine);
}

void RegisterScriptTable_Generic(asIScriptEngine *engine)
{
	int r;

	// Register the cleanup callback for the object type cache
	engine->SetEngineUserDataCleanupCallback(STableCache::Cleanup, TABLE_CACHE);

#if AS_CAN_USE_CPP11
	// With C++11 it is possible to use asGetTypeTraits to automatically determine the correct flags that represents the C++ class
	r = engine->RegisterObjectType("tableValue", sizeof(CScriptTableValue), asOBJ_VALUE | asOBJ_ASHANDLE | asOBJ_GC | asGetTypeTraits<CScriptTableValue>()); assert( r >= 0 );
#else
	r = engine->RegisterObjectType("tableValue", sizeof(CScriptTableValue), asOBJ_VALUE | asOBJ_ASHANDLE | asOBJ_GC | asOBJ_APP_CLASS_CD); assert( r >= 0 );
#endif
	r = engine->RegisterObjectBehaviour("tableValue", asBEHAVE_CONSTRUCT, "void f()", asFUNCTION(CScriptTableValue_Construct_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectBehaviour("tableValue", asBEHAVE_DESTRUCT, "void f()", asFUNCTION(CScriptTableValue_Destruct_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectBehaviour("tableValue", asBEHAVE_ENUMREFS, "void f(int&in)", asFUNCTION(CScriptTableValue_EnumReferences_Generic), asCALL_GENERIC); assert(r >= 0);
	r = engine->RegisterObjectBehaviour("tableValue", asBEHAVE_RELEASEREFS, "void f(int&in)", asFUNCTION(CScriptTableValue_ReleaseReferences_Generic), asCALL_GENERIC); assert(r >= 0);
	r = engine->RegisterObjectMethod("tableValue", "tableValue &opAssign(const tableValue &in)", asFUNCTION(CScriptTableValue_opCopyAssign_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectMethod("tableValue", "tableValue &opHndlAssign(const ?&in)", asFUNCTION(CScriptTableValue_opAssign_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectMethod("tableValue", "tableValue &opHndlAssign(const tableValue &in)", asFUNCTION(CScriptTableValue_opCopyAssign_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectMethod("tableValue", "tableValue &opAssign(const ?&in)", asFUNCTION(CScriptTableValue_opAssign_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectMethod("tableValue", "tableValue &opAssign(double)", asFUNCTION(CScriptTableValue_opAssign_double_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectMethod("tableValue", "tableValue &opAssign(int64)", asFUNCTION(CScriptTableValue_opAssign_int64_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectMethod("tableValue", "void opCast(?&out)", asFUNCTION(CScriptTableValue_opCast_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectMethod("tableValue", "void opConv(?&out)", asFUNCTION(CScriptTableValue_opCast_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectMethod("tableValue", "int64 opConv()", asFUNCTION(CScriptTableValue_opConvInt_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectMethod("tableValue", "double opConv()", asFUNCTION(CScriptTableValue_opConvDouble_Generic), asCALL_GENERIC); assert( r >= 0 );

	r = engine->RegisterObjectType("table", sizeof(CScriptTable), asOBJ_REF | asOBJ_GC); assert( r >= 0 );
	r = engine->RegisterObjectBehaviour("table", asBEHAVE_FACTORY, "table@ f()", asFUNCTION(ScriptTableFactory_Generic), asCALL_GENERIC); assert( r>= 0 );
	r = engine->RegisterObjectBehaviour("table", asBEHAVE_LIST_FACTORY, "table @f(int &in) {repeat {uint64, ?}}", asFUNCTION(ScriptTableListFactory_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectBehaviour("table", asBEHAVE_ADDREF, "void f()", asFUNCTION(ScriptTableAddRef_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectBehaviour("table", asBEHAVE_RELEASE, "void f()", asFUNCTION(ScriptTableRelease_Generic), asCALL_GENERIC); assert( r >= 0 );

	r = engine->RegisterObjectMethod("table", "table &opAssign(const table &in)", asFUNCTION(ScriptTableAssign_Generic), asCALL_GENERIC); assert( r >= 0 );

	r = engine->RegisterObjectMethod("table", "void set(const uint64 &in, const ?&in)", asFUNCTION(ScriptTableSet_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectMethod("table", "bool get(const uint64 &in, ?&out) const", asFUNCTION(ScriptTableGet_Generic), asCALL_GENERIC); assert( r >= 0 );

	r = engine->RegisterObjectMethod("table", "void set(const uint64 &in, const int64&in)", asFUNCTION(ScriptTableSetInt_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectMethod("table", "bool get(const uint64 &in, int64&out) const", asFUNCTION(ScriptTableGetInt_Generic), asCALL_GENERIC); assert( r >= 0 );

	r = engine->RegisterObjectMethod("table", "void set(const uint64 &in, const double&in)", asFUNCTION(ScriptTableSetFlt_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectMethod("table", "bool get(const uint64 &in, double&out) const", asFUNCTION(ScriptTableGetFlt_Generic), asCALL_GENERIC); assert( r >= 0 );

	r = engine->RegisterObjectMethod("table", "bool exists(const uint64 &in) const", asFUNCTION(ScriptTableExists_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectMethod("table", "bool isEmpty() const", asFUNCTION(ScriptTableIsEmpty_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectMethod("table", "uint getSize() const", asFUNCTION(ScriptTableGetSize_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectMethod("table", "bool delete(const uint64 &in)", asFUNCTION(ScriptTableDelete_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectMethod("table", "void deleteAll()", asFUNCTION(ScriptTableDeleteAll_Generic), asCALL_GENERIC); assert( r >= 0 );

	r = engine->RegisterObjectMethod("table", "array<uint64> @getKeys() const", asFUNCTION(CScriptTableGetKeys_Generic), asCALL_GENERIC); assert( r >= 0 );

	r = engine->RegisterObjectMethod("table", "tableValue &opIndex(const uint64 &in)", asFUNCTION(CScriptTable_opIndex_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectMethod("table", "const tableValue &opIndex(const uint64 &in) const", asFUNCTION(CScriptTable_opIndex_const_Generic), asCALL_GENERIC); assert( r >= 0 );

	// Register GC behaviours
	r = engine->RegisterObjectBehaviour("table", asBEHAVE_GETREFCOUNT, "int f()", asFUNCTION(ScriptTableGetRefCount_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectBehaviour("table", asBEHAVE_SETGCFLAG, "void f()", asFUNCTION(ScriptTableSetGCFlag_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectBehaviour("table", asBEHAVE_GETGCFLAG, "bool f()", asFUNCTION(ScriptTableGetGCFlag_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectBehaviour("table", asBEHAVE_ENUMREFS, "void f(int&in)", asFUNCTION(ScriptTableEnumReferences_Generic), asCALL_GENERIC); assert( r >= 0 );
	r = engine->RegisterObjectBehaviour("table", asBEHAVE_RELEASEREFS, "void f(int&in)", asFUNCTION(ScriptTableReleaseAllReferences_Generic), asCALL_GENERIC); assert( r >= 0 );

	// Support foreach
	r = engine->RegisterObjectType("tableIter", 0, asOBJ_REF); assert(r >= 0);
	r = engine->RegisterObjectBehaviour("tableIter", asBEHAVE_ADDREF, "void f()", asFUNCTION(ScriptTableIterAddRef_Generic), asCALL_GENERIC); assert(r >= 0);
	r = engine->RegisterObjectBehaviour("tableIter", asBEHAVE_RELEASE, "void f()", asFUNCTION(ScriptTableIterRelease_Generic), asCALL_GENERIC); assert(r >= 0);

	r = engine->RegisterObjectMethod("table", "tableIter @opForBegin() const", asFUNCTION(ScriptTable_opForBegin_Generic), asCALL_GENERIC); assert(r >= 0);
	r = engine->RegisterObjectMethod("table", "bool opForEnd(tableIter @+) const", asFUNCTION(ScriptTable_opForEnd_Generic), asCALL_GENERIC); assert(r >= 0);
	r = engine->RegisterObjectMethod("table", "tableIter @+ opForNext(tableIter @+) const", asFUNCTION(ScriptTable_opForNext_Generic), asCALL_GENERIC); assert(r >= 0);
	r = engine->RegisterObjectMethod("table", "const tableValue &opForValue0(tableIter @+) const", asFUNCTION(ScriptTable_opForValue0_Generic), asCALL_GENERIC); assert(r >= 0);
	r = engine->RegisterObjectMethod("table", "const uint64 &opForValue1(tableIter @+) const", asFUNCTION(ScriptTable_opForValue1_Generic), asCALL_GENERIC); assert(r >= 0);

	// Cache some things the dictionary will need at runtime
	STableCache::Setup(engine);
}

END_AS_NAMESPACE


