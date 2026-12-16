/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
memory manager for new and delete.
the compiler generates code that calls slids:memory:alloc and free.

warning: do not call new or delete from within these functions.
for reasons that should be obvious.
but that means no calls to println(String).
and no calls to dump(#x).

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
const intptr kHuge = 1024*1024;

HugeHeader(
    (const char)[] debug_info_ = nullptr,
    intptr size_ = 0,
    uint8 user_data_[0]
) {
}

DoubleCircularList(
    DoubleCircularList^ prev_ = nullptr,
    DoubleCircularList^ next_ = nullptr
) {
    void init() {
        prev_ = ^self;
        next_ = ^self;
    }

    DoubleCircularList^ first() {
        if (prev_ == ^self) {
            return nullptr;
        }
        return next_;
    }

    /* insert at the end of the circle. */
    void insert(mutable DoubleCircularList^ dcl) {
        dcl^.next_ = ^self;
        dcl^.prev_ = prev_;
        prev_^.next_ = dcl;
        prev_ = dcl;
    }

    /* remove ourselves from the list. */
    void remove() {
        if (next_ == ^self) {
            return;
        }
        next_^.prev_ = prev_;
        prev_^.next_ = next_;
    }
}

SmallBucket(
    uint8 size_ = 0,
    DoubleCircularList free_banks_,
    DoubleCircularList full_banks_,

    /* debugging */
    int64 nallocs_ = 0,
    int64 nfrees_ = 0
) {
    void init(uint8 size) {
        size_ = size;
        free_banks_.init();
        full_banks_.init();
    }
}

const int kNSmallBlocks32 = 252;
const int kBitMapSize = 32;

SmallBank(
    DoubleCircularList chain_,
    uint8 bitmap_[kBitMapSize], /* 0=block used, 1=free. */
    uint8 size_, /* 32,64,128 */
    uint8 step_, /* 1,2,4 */
    uint8 count_, /* 252,126,63 */
    uint8 used_,
    uint8 free_,
    uint8 pad_[10],
    uint8 index_ = 1,
    uint8 user_data_[0]
) {
    void init(uint8 size) {
        /* initialize the fields. */
        size_ = size;
        step_ = size / 32;
        count_ uint8 = kNSmallBlocks32 * 32 / size;
        used_ = 0;
        free_ = count_;
        uint8 mask = 0;
        switch (size) {
            32: { mask = 0xFF; }
            64: { mask = 0x55; }
            128: { mask = 0x11; }
        }
        for (p^ : bitmap_) {
            p^ = mask;
        }
        for (p^ : pad_) {
            p^ = 0;
        }

        /*
        initialize all of the block headers.
        one byte immediately before the block.
        this index is one-based.
        */
        for (
            uint8 idx = 1,
            ptr = <uint8[]> ^index_
        ) (idx <= kNSmallBlocks32) {
            idx += step_;
            ptr += size;
        } {
            ptr^ = idx;
        }
    }
}

/* oddly, sizeof is not a constant. */
intptr small_bank_size() {
    return sizeof(SmallBank) + kNSmallBlocks32*32;
}

MemoryManager(
    /* small banks */
    SmallBucket small32_,
    SmallBucket small64_,
    SmallBucket small128_,

    /* debugging */
    bool show_exit_report_ = false,
    int64 nallocs_medium_ = 0,
    int64 nfrees_medium_ = 0,
    int64 nallocs_huge_ = 0,
    int64 nfrees_huge_ = 0,
    int64 dbg_errors_ = 0
) {
    _() {
        small32_.init(32);
        small64_.init(64);
        small128_.init(128);
    }
    ~() {
    }

    /* dispatch to the appropriate allocator. */
    void^ alloc(intptr size) {
        /*
        we steal a byte from the field that holds the size.
        so we can't allocate more memory than will fit in 7 bytes.
        */
        if (size < 0) {
            dbg_errors_++;
            return nullptr;
        }
        if (size >= (1<<(7*8))) {
            dbg_errors_++;
            return nullptr;
        }

        /* allocate a small block. */
        if (size < 32) {
            return alloc_small(^small32_);
        }
        if (size < 64) {
            return alloc_small(^small64_);
        }
        if (size < 128) {
            return alloc_small(^small128_);
        }

        /* round up the size. */
        size = (size + 0x0F) & ~0x0F;

        /* allocate a huge block. */
        if (size > kHuge) {
            return alloc_huge(size);
        }

        /* allocate a standard block. */
        return alloc_medium(size);
    }

    /* allocate a small block from the bucket. */
    void^ alloc_small(
        mutable SmallBucket^ bucket
    ) {
        bucket^.nallocs_++;

        /* get the first free bank. */
        bank = <SmallBank^> <void^> bucket^.free_banks_.first();

        /* allocate a new bank. */
        if (bank == nullptr) {
            /* placement new calls ctor. */
            sz = small_bank_size();
            tmp = stdc:malloc(sz);
            bank = new(tmp) SmallBank;
            bank^.init(bucket^.size_);
            bucket^.free_banks_.insert(^bank^.chain_);
        }

        /*
        find the first free block.
        this index is zero-based.
        */
        idx = 0;
        for (i : 0..kBitMapSize) {
            bm = bank^.bitmap_[i];
            if (bm == 0) {
                continue;
            }
            for (k : 0..8) {
                bit uint8 = 1 << k;
                if (bm & bit) {
                    idx = i * 8 + k;
                    bank^.bitmap_[i] &= ~bit;
                    break outer;
                }
            }
        } :outer;

        /* adjust counters. */
        bank^.used_++;
        bank^.free_--;

        /* switch chains when the block fills. */
        if (bank^.free_ == 0) {
            bank^.chain_.remove();
            bucket^.full_banks_.insert(^bank^.chain_);
        }

        /* return pointer to user data. */
        offset = 32 * idx;
        return ^bank^.user_data_[offset];
    }

    /* allocate a standard block. */
    void^ alloc_medium(intptr size) {
        nallocs_medium_++;
        nallocs_huge_--;
        return alloc_huge(size);
    }

    /* allocate a huge block. */
    void^ alloc_huge(intptr size) {
        nallocs_huge_++;

        /* allocate memory for the header. */
        full_size = sizeof(HugeHeader) + size;
        tmp = stdc:malloc(full_size);
        if (tmp == nullptr) {
            return nullptr;
        }

        /* placement new calls the ctor. */
        hdr = new(tmp) HugeHeader;

        /* populate the header. */
        hdr^.debug_info_ = nullptr;
        hdr^.size_ = size;

        /* return the user data. */
        return <void^> ^hdr^.user_data_;
    }

    /* dispatch to the appropriate free function. */
    void free(void^ ptr) {
        if (ptr == nullptr) {
            return;
        }

        /* check for bad pointer. */
        intptr raw = ptr;
        if (raw & 0x0F) {
            /*
            this pointer was definitely not returned by alloc.
            we should really assert here.
            but not brave enought. yet.
            */
            ++dbg_errors_;
            return;
        }

        /* free small blocks. */
        small = <uint8[]> ptr;
        --small;
        if (small^ > 0) {
            free_small(ptr);
            return;
        }

        /* free huge blocks. */
        huge = <HugeHeader[]> ptr;
        --huge;
        if (huge^.size_ > kHuge) {
            ++nfrees_huge_;
            stdc:free(huge);
            return;
        }

        /* free standard blocks. */
        free_medium(ptr);
    }

    /* free a small block. */
    void free_small(void^ raw_ptr) {
        /* get the one-based block index. */
        ptr = <uint8[]> raw_ptr;
        idx int = ptr[-1] - 1;

        /* move to the first user block. */
        first = ptr - 32*idx;

        /* move to the header. */
        raw_hdr = first - sizeof(SmallBank);
        bank = <SmallBank^> raw_hdr;

        /* set the free bit. */
        byte = idx / 8;
        rem = idx - 8 * byte;
        bit uint8 = 1 << rem;
        bank^.bitmap_[byte] |= bit;

        /* get the bank's bucket. */
        bucket = from_bank(bank^);
        bucket^.nfrees_++;

        /* switch chains when a full block frees. */
        if (bank^.free_ == 0) {
            bank^.chain_.remove();
            bucket^.free_banks_.insert(^bank^.chain_);
        }

        /* update the counters. */
        bank^.free_++;
        bank^.used_--;
    }

    /* free standard block. */
    void free_medium(void^ ptr) {
        huge = <HugeHeader[]> ptr;
        --huge;
        ++nfrees_medium_;
        stdc:free(huge);
    }

    SmallBucket^ from_bank(
        SmallBank^ bank
    ) {
        switch (bank^.size_) {
            32: { return ^small32_; }
            64: { return ^small64_; }
            128: { return ^small128_; }
        }
        /* we're gonna crash. */
        dbg_errors_++;
        return nullptr;
    }

    void show_exit_report(bool enabled) {
        show_exit_report_ = enabled;
    }

    void exit() {
        if (show_exit_report_) {
            print();
        }
    }

    void print() {
        /* grab counts before dump changes them. */
        nallocs32 = small32_.nallocs_;
        nfrees32 = small32_.nfrees_;
        nallocs64 = small64_.nallocs_;
        nfrees64 = small64_.nfrees_;
        nallocs128 = small128_.nallocs_;
        nfrees128 = small128_.nfrees_;
        nallocs_medium = nallocs_medium_;
        nfrees_medium = nfrees_medium_;
        nallocs_huge = nallocs_huge_;
        nfrees_huge = nfrees_huge_;
        errors = dbg_errors_;

        leaked32 = nallocs32 - nfrees32;
        dump(#nallocs32);
        dump(#nfrees32);
        dump(#leaked32);

        leaked64 = nallocs64 - nfrees64;
        dump(#nallocs64);
        dump(#nfrees64);
        dump(#leaked64);

        leaked128 = nallocs128 - nfrees128;
        dump(#nallocs128);
        dump(#nfrees128);
        dump(#leaked128);

        leaked_medium = nallocs_medium - nfrees_medium;
        dump(#nallocs_medium);
        dump(#nfrees_medium);
        dump(#leaked_medium);

        leaked_huge = nallocs_huge - nfrees_huge;
        dump(#nallocs_huge);
        dump(#nfrees_huge);
        dump(#leaked_huge);

        dump(#errors);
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
    /* placement new calls ctor. */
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
    g_mm^.exit();
}

/* allocate raw memory. */
void^ alloc(intptr size) {
    return g_mm^.alloc(size);
}

/* free memory allocated by alloc. */
void free(void^ ptr) {
    g_mm^.free(ptr);
}

void show_exit_report(bool enabled) {
    g_mm^.show_exit_report(enabled);
}

}
} /* slids:memory */
