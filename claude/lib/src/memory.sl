/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
memory manager for new and delete.
the compiler generates code that calls slids:memory:alloc and free.

warning: do not call new or delete from within these functions.
for reasons that should be obvious.
but that means no calls to println(String);

alloc must return pointers aligned to 16 bytes.
slids will sometimes add a count prefix.
new is aligned to 8 bytes.
slids knows the pointer has a count because it's
8 byte aligned instead of 16.

we assume malloc is aligned to 16 bytes.
we keep all of our headers and data structures padded to
multiples of 16 bytes.

the general structure is the user data block has an inter-block
header before and after.
the previous header is recovered from the user's pointer.

we break up the allocations into small, normal, and huge.
small and normal sized new and delete must be constant time fast.
huge sized blocks call through to c's malloc and free.

small banks:
  header (48 bytes):
    link to next bank
    link to previous bank
    bitmap of used blocks = 252 bits = 16 bytes
    block size = 32,64,128
    number used/free blocks
    pad bytes
    index byte 1,2,3.. or 1,3,5... or 1,5,9...
  data [252,126,63] (8064 bytes)
    user bytes = 31,63,127
    index byte 1..255
  debugging [252] (2016 bytes):
    source site information
  total size = 48+8064+2016

arena:
  standard header (32 bytes):
    prev block size
    debug info or link to prev free block in bucket
    nullptr or link to next free block in bucket
    next block size
  user data:
    any size
  standard header (32 bytes):

huge block:
  header (16 bytes):
    debug info
    size > HUGE
  user data:
    any size
  no trailer

we know what type of block we're looking because:
small block: the byte before the pointer is non-zero
huge block: the size before the pointer is greater than HUGE.
normal block: everything else.

small banks are allocated as needed.
there are three small bank buckets.
each small bucket contains doubly circularly linked lists for banks
that are full and banks that have free blocks.
small banks are never freed.

there is no extra data for huge blocks.
they are allocated and freed as needed.

arenas are allocated as needed.
an arena will hold exactly one block of size HUGE.
the memory allocated for an arena includes:
a leading header, HUGE bytes, and a trailing header.
arenas are never freed.
blocks within the arenas are collectively tracked by standard buckets.
each bucket contains a doubly circularly linked list of free blocks.
each bucket has a size: (possibly) 256, 512, 1024, ... 1M.
every block in the bucket is at least that size.
new finds the smallest non-empty bucket and removes the first block.
the block is split if there's enough room for an inter-block header
(32 bytes) plus a smallest size block (256 bytes).
the split block is added to appropriate bucket.
delete merges with the previous and next blocks if they are free.
the old blocks are removed from their bucket.
the new (possibly bigger) free block is added to the appropriate bucket.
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

/*
alloc requests larger than this will directly call
stdc:malloc() and stdc:free().
*/
const intptr kHuge = 0;

HugeHeader(
    (const char)[] debug_info_,
    intptr size_
) {
}

DoubleCircularList(
    DoubleCircularList^ prev_,
    DoubleCircularList^ next_
) {
    void init() {
        prev_ = ^self;
        next_ = ^self;
    }

    DoubleCircularList^ first() {
        if (prev_ == next_) {
            return nullptr;
        }
        return next_;
    }

    /* our next points at the new entry. */
    void insert(mutable DoubleCircularList^ dcl) {
        dcl^.next_ = next_;
        dcl^.prev_ = ^self;
        next_ = dcl;
    }
}

SmallBucket(
    DoubleCircularList free_banks_,
    DoubleCircularList full_banks_
) {
    _() {
        free_banks_.init();
        full_banks_.init();
    }
    ~() {
    }
}

const int kNSmallBlocks32 = 252;

SmallHeader(
    DoubleCircularList chain,
    uint8 bitmap_[16], /* 1=block used, 0=free. */
    uint8 size_, /* 32,64,128 */
    uint8 step_, /* 1,2,4 */
    uint8 count_, /* 252,126,63 */
    uint8 used_,
    uint8 free_,
    uint8 pad_[10],
    uint8 index_ = 1
) {
    void init() {
        step_ = size_ / 32;
        count_ uint8 = kNSmallBlocks32 * 32 / size_;
        used_ = 0;
        free_ = count_;
        for (p^ : bitmap_) {
            p^ = 0;
        }
        for (p^ : pad_) {
            p^ = 0;
        }
        index_ = 1;
    }
}

SmallBank(
    SmallHeader hdr_,
    uint8 blocks_[kNSmallBlocks32*32]
) {
    void init32() {
        hdr_.size_ = 32;
        init();
    }

    void init() {
        /* finish initalizing the header. */
        hdr_.init();

        /*
        initialize all of the block headers.
        one byte immediately before the block.
        */
        for (
            uint8 idx = 1,
            ptr = <uint8[]> ^hdr_.index_
        ) (idx < kNSmallBlocks32) {
            idx += hdr_.step_;
            ptr += hdr_.size_;
        } {
            ptr^ = idx;
        }
    }
}

MemoryManager(
    /* small banks */
    SmallBucket small32_,

    /* debugging */
    intptr count_news_,
    intptr count_frees_
) {
    _() { }
    ~() { }

    void^ alloc(intptr size) {
        ++count_news_;

        /* round up the size. */
        size = (size + 0x0F) & ~0x0F;

        /* dispatch. */
        if (size > kHuge) {
            return alloc_huge(size);
        }
        return alloc_huge(size);
    }

    void^ alloc_huge(intptr size) {
        /* allocate memory for the header. */
        full_size = sizeof(HugeHeader) + size;
        hdr HugeHeader[] = stdc:malloc(full_size);
        if (hdr == nullptr) {
            return nullptr;
        }

        /* populate the header. */
        hdr^.debug_info_ = nullptr;
        hdr^.size_ = size;

        /* return the user data. */
        return <void^> ^hdr[1];
    }

    void free(void^ ptr) {
        if (ptr == nullptr) {
            return;
        }
        ++count_frees_;

        /* free huge blocks. */
        huge HugeHeader[] = ptr;
        --huge;
        if (huge^.size_ > kHuge) {
            stdc:free(huge);
            return;
        }

        stdc:free(ptr);
    }

    void print() {
        dump(#count_news_);
        dump(#count_frees_);
        leaked = count_news_ - count_frees_;
        dump(#leaked);
        size = sizeof(SmallBank);
        dump(#size);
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
    g_mm^.print();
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
