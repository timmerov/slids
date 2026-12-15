/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
memory manager for new and delete.

they call slids:memory:alloc and free.

warning: do not call new or delete from within these functions.
for reasons that should be obvious.
but that means no calls to println(String);
*/

import slids.memory;

/* slids:memory namespace */
slids {
memory {

stdc import {
    void^ malloc(intptr size);
    void free(void^ ptr);
}

MemoryManager() {
    _() {
    }

    ~() {
    }

    void^ alloc(intptr size) {
        return stdc:malloc(size);
    }

    void free(void^ ptr) {
        stdc:free(ptr);
    }
}

global MemoryManager^ g_mm = nullptr;

/*
initialize the memory manager.
called at start of main.
automatically if main is a slids function.
must be called manually if main is foreign.
*/
void init() {
    if (g_mm) {
        return;
    }
    sz = sizeof(MemoryManager);
    ptr = stdc:malloc(sz);
    g_mm = new(ptr) MemoryManager;
}

/*
tear down the memory manager.
called at end of main.
automatically if main is a slids function.
must be called manually if main is foreign.
*/
void exit() {
    /* do nothing. */
}

/* allocate raw memory. */
void^ alloc(intptr size) {
    return g_mm^.alloc(size);
}

/* free memory allocated by alloc. */
void free(void^ ptr) {
    g_mm^.free(ptr);
}

}
} /* slids:memory */
