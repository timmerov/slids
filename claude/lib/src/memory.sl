/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
memory manager for new and delete.

they call slids:memory:alloc and free.
*/

import slids.memory;

/* slids:memory namespace */
slids {
memory {

stdc import {
    void^ malloc(intptr size);
    void free(void^ ptr);
}

void^ alloc(intptr size) {
    return stdc:malloc(size);
}

void free(void^ ptr) {
    stdc:free(ptr);
}

}
} /* slids:memory */
