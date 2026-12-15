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

import slids.dump;
import slids.memory;

/* slids:memory namespace */
slids {
memory {

stdc import {
    void^ malloc(intptr size);
    void free(void^ ptr);
}

MemoryManager(
    /*intptr count31_,
    intptr count63_,
    intptr count128_,
    intptr count256_,
    intptr count1k_,
    intptr count4k_,
    intptr count16k_,
    intptr count_bigger_,*/
    intptr count_news_,
    intptr count_frees_
) {
    _() {
    }

    ~() {
    }

    void^ alloc(intptr size) {
        /*if (size <= 31) {
            ++count31_;
        } else if (size <= 63) {
            ++count63_;
        } else if (size <= 128) {
            ++count128_;
        } else if (size <= 256) {
            ++count256_;
        } else if (size <= 1*1024) {
            ++count1k_;
        } else if (size <= 4*1024) {
            ++count4k_;
        } else if (size <= 16*1024) {
            ++count16k_;
        } else {
            ++count_bigger_;
        }*/
        ++count_news_;
        return stdc:malloc(size);
    }

    void free(void^ ptr) {
        if (ptr) {
            ++count_frees_;
            stdc:free(ptr);
        }
    }

    void print() {
        /*
        dump(#count31_);
        dump(#count63_);
        dump(#count128_);
        dump(#count256_);
        dump(#count1k_);
        dump(#count4k_);
        dump(#count16k_);
        dump(#count_bigger_);
        */
        dump(#count_news_);
        dump(#count_frees_);
        leaked = count_news_ - count_frees_;
        dump(#leaked);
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
    //g_mm^.print();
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
