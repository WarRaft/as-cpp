// What cpp/run.cpp and cpp/save.cpp share: a script being run, a thread.
#ifndef ASC_RUN_H
#define ASC_RUN_H

#include <angelscript.h>
#include <vector>

// A thread's: how many statements it may still do, the host told each one's.
typedef void (*asc_line_fn)(void *host, asIScriptContext *ctx);

struct asc_run {
    asIScriptEngine *engine;
    asIScriptModule *module;
    // Methods' and closures' handles given to the game, each a number for good
    // (a trigger's action is never let go either).
    std::vector<asIScriptFunction *> delegates;
    std::vector<asIScriptContext *> idle;
    asc_line_fn line;
    void *host;
    // What a loaded thread's references point at that nothing else holds.
    std::vector<void *> kept;
};

struct asc_thread {
    asc_run *run;
    asIScriptContext *ctx;
    size_t left;
    bool limit;
};

asIScriptContext *asc_context(asc_run *r);

#endif
