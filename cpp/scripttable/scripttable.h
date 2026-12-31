// as-cpp: UjAPI's `table`, AngelScript's dictionary add-on with uint64 keys
// (made of add_on/scriptdictionary: names changed, the key a uint64).
#ifndef SCRIPTTABLE_H
#define SCRIPTTABLE_H

// The dictionary class relies on the script string object, thus the script
// string type must be registered with the engine before registering the
// dictionary type

#ifndef ANGELSCRIPT_H
// Avoid having to inform include path if header is already include before
#include <angelscript.h>
#endif

// By default the CScriptTable use the std::string for the keys.
// If the application uses a custom string type, then this typedef
// can be changed accordingly.
typedef asQWORD tableKey_t;

// Forward declare CScriptTableValue so we can typedef the internal map type
BEGIN_AS_NAMESPACE
class CScriptTableValue;
END_AS_NAMESPACE

// C++11 introduced the std::unordered_map which is a hash map which is
// is generally more performatic for lookups than the std::map which is a
// binary tree.
// TODO: memory: The map allocator should use the asAllocMem and asFreeMem
#if 0 // as-cpp: in the keys' order, the same everywhere
#include <unordered_map>
typedef std::unordered_map<tableKey_t, AS_NAMESPACE_QUALIFIER CScriptTableValue> tableMap_t;
#else
#include <map>
typedef std::map<tableKey_t, AS_NAMESPACE_QUALIFIER CScriptTableValue> tableMap_t;
#endif


#ifdef _MSC_VER
// Turn off annoying warnings about truncated symbol names
#pragma warning (disable:4786)
#endif




// Sometimes it may be desired to use the same method names as used by C++ STL.
// This may for example reduce time when converting code from script to C++ or
// back.
//
//  0 = off
//  1 = on

#ifndef AS_USE_STLNAMES
#define AS_USE_STLNAMES 0
#endif


BEGIN_AS_NAMESPACE

class CScriptArray;
class CScriptTable;

class CScriptTableValue
{
public:
	CScriptTableValue() : m_valueObj(0), m_engine(0), m_typeId(0) {};
	CScriptTableValue(asIScriptEngine* engine) : m_valueObj(0), m_engine(engine), m_typeId(0) {};
	CScriptTableValue(asIScriptEngine *engine, void *value, int typeId);

	// Destructor must not be called without first calling FreeValue, otherwise a memory leak will occur
	~CScriptTableValue();

	// Replace the stored value
	void Set(void *value, int typeId);
	void Set(const asINT64 &value);
	void Set(const double &value);
	void Set(CScriptTableValue &value);

	// Gets the stored value. Returns false if the value isn't compatible with the informed typeId
	bool Get(void *value, int typeId) const;
	bool Get(asINT64 &value) const;
	bool Get(double &value) const;

	// Returns the address of the stored value for inspection
	const void *GetAddressOfValue() const;

	// Returns the type id of the stored value
	int  GetTypeId() const;

	// Free the stored value
	void FreeValue();

	// GC callback
	void ReleaseReferences(asIScriptEngine* engine);
	void EnumReferences(asIScriptEngine *engine);

protected:
	friend class CScriptTable;

	union
	{
		asINT64 m_valueInt;
		double  m_valueFlt;
		void   *m_valueObj;
	};
	asIScriptEngine* m_engine;
	int m_typeId;
};

class CScriptTable
{
public:
	// Factory functions
	static CScriptTable *Create(asIScriptEngine *engine);

	// Called from the script to instantiate a dictionary from an initialization list
	static CScriptTable *Create(asBYTE *buffer);

	// Reference counting
	void AddRef() const;
	void Release() const;

	// Reassign the dictionary
	CScriptTable &operator =(const CScriptTable &other);

	// Sets a key/value pair
	void Set(const tableKey_t &key, void *value, int typeId);
	void Set(const tableKey_t &key, const asINT64 &value);
	void Set(const tableKey_t &key, const double &value);

	// Gets the stored value. Returns false if the value isn't compatible with the informed typeId
	bool Get(const tableKey_t &key, void *value, int typeId) const;
	bool Get(const tableKey_t &key, asINT64 &value) const;
	bool Get(const tableKey_t &key, double &value) const;

	// Index accessors. If the dictionary is not const it inserts the value if it doesn't already exist
	// If the dictionary is const then a script exception is set if it doesn't exist and a null pointer is returned
	CScriptTableValue *operator[](const tableKey_t &key);
	const CScriptTableValue *operator[](const tableKey_t &key) const;

	// Returns the type id of the stored value, or negative if it doesn't exist
	int GetTypeId(const tableKey_t &key) const;

	// Returns true if the key is set
	bool Exists(const tableKey_t &key) const;

	// Returns true if there are no key/value pairs in the dictionary
	bool IsEmpty() const;

	// Returns the number of key/value pairs in the dictionary
	asUINT GetSize() const;

	// Deletes the key
	bool Delete(const tableKey_t &key);

	// Deletes all keys
	void DeleteAll();

	// Get an array of all keys
	CScriptArray *GetKeys() const;

	// STL style iterator
	class CIterator
	{
	public:
		void operator++();    // Pre-increment
		void operator++(int); // Post-increment

		// This is needed to support C++11 range-for
		CIterator &operator*();

		bool operator==(const CIterator &other) const;
		bool operator!=(const CIterator &other) const;

		// Accessors
		const tableKey_t &GetKey() const;
		int              GetTypeId() const;
		bool             GetValue(asINT64 &value) const;
		bool             GetValue(double &value) const;
		bool             GetValue(void *value, int typeId) const;
		const void *     GetAddressOfValue() const;

	protected:
		friend class CScriptTable;

		CIterator();
		CIterator(const CScriptTable &dict,
		          tableMap_t::const_iterator it);

		CIterator &operator=(const CIterator &) {return *this;} // Not used

		tableMap_t::const_iterator m_it;
		const CScriptTable &m_dict;
	};

	CIterator begin() const;
	CIterator end() const;
	CIterator find(const tableKey_t &key) const;

	// Iterator to support foreach in script
	class CScriptTableIter
	{
	public: 
		// Reference counting
		void AddRef() const;
		void Release() const;

	protected:
		friend class CScriptTable;

		CIterator iter;
		mutable int refCount;
		asUINT iterGuard;

		CScriptTableIter(const CScriptTable* dict);
		~CScriptTableIter();
	};

	CScriptTableIter* opForBegin() const;
	bool opForEnd(const CScriptTableIter &iter) const;
	CScriptTableIter* opForNext(CScriptTableIter& iter) const;
	const CScriptTableValue& opForValue0(const CScriptTableIter& iter) const;
	const tableKey_t& opForValue1(const CScriptTableIter& iter) const;

	// Garbage collections behaviours
	int GetRefCount();
	void SetGCFlag();
	bool GetGCFlag();
	void EnumReferences(asIScriptEngine *engine);
	void ReleaseAllReferences(asIScriptEngine *engine);

protected:
	// Since the dictionary uses the asAllocMem and asFreeMem functions to allocate memory
	// the constructors are made protected so that the application cannot allocate it
	// manually in a different way
	CScriptTable(asIScriptEngine *engine);
	CScriptTable(asBYTE *buffer);

	// We don't want anyone to call the destructor directly, it should be called through the Release method
	virtual ~CScriptTable();

	// Cache the object types needed
	void Init(asIScriptEngine *engine);

	// Our properties
	asIScriptEngine *engine;
	mutable int      refCount;
	mutable bool     gcFlag;
	tableMap_t        dict;
	asUINT           iterGuard;
};

// This function will determine the configuration of the engine
// and use one of the two functions below to register the dictionary object
void RegisterScriptTable(asIScriptEngine *engine);

// Call this function to register the math functions
// using native calling conventions
void RegisterScriptTable_Native(asIScriptEngine *engine);

// Use this one instead if native calling conventions
// are not supported on the target platform
void RegisterScriptTable_Generic(asIScriptEngine *engine);

END_AS_NAMESPACE

#endif
