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
each bucket has a size: (possibly) 128, 256, 512, 1024, ... 1M.
every block in the bucket is at least that size.
new finds the smallest non-empty bucket and removes the first block.
the block is split if there's enough room for an inter-block header
(32 bytes) plus a smallest size block (128 bytes).
the split block is added to appropriate bucket.
delete merges with the previous and next blocks if they are free.
the old blocks are removed from their bucket.
the new (possibly bigger) free block is added to the appropriate bucket.

note:
i'm a bit inconsistent about calling placement new and dtor.
*/

import slids.dump;
import slids.memory;
import slids.string;

/* slids:memory namespace */
slids {
memory {

stdc import {
    void^ malloc(intptr size);
    void free(void^ ptr);

    /* for debugging. */
    int32 printf(char[] fmt, int64 x);
}

/* useful alias. */
alias StringLiteral = (const char)[];

/*
alloc requests larger than this will directly call
stdc:malloc() and stdc:free().
*/
const intptr kHuge = 1*1024*1024;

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
    SmallBank^ root_ = nullptr,

    /* debugging */
    int64 nallocs_ = 0,
    int64 nfrees_ = 0
) {
    void init(uint8 size) {
        size_ = size;
        free_banks_.init();
        full_banks_.init();
    }

    void print_leaks() {
        for (bank = root_) (bank) { bank = bank^.next_; } {
            bank^.print_leaks();
        }
    }

    void free_banks() {
        SmallBank^ next = nullptr;
        for (bank = root_) (bank) { bank = next; } {
            next = bank^.next_;
            bank^.~();
            stdc:free(bank);
        }
    }
}

const int kNSmallBlocks32 = 252;
const int kBitMapSize = 32;

SmallBank(
    DoubleCircularList chain_, /* must be first. */
    SmallBank^ next_,
    uint8 bitmap_[kBitMapSize], /* 0=block used, 1=free. */
    uint8 size_, /* 32,64,128 */
    uint8 step_, /* 1,2,4 */
    uint8 count_, /* 252,126,63 */
    uint8 used_,
    uint8 free_,
    uint8 pad_[2],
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

        /* clear all of the debug strings. */
        dsp = <StringLiteral[]> ^user_data_[kNSmallBlocks32*32];
        for (i : 0..kNSmallBlocks32) {
            dsp++^ = nullptr;
        }
    }

    void print_leaks() {
        dsp = <StringLiteral[]> ^user_data_[kNSmallBlocks32*32];
        for (i : 0..kBitMapSize) {
            bm = bitmap_[i];
            for (k = 0) (k < 8) { k += step_; } {
                bit uint8 = 1 << k;
                if ((bm & bit) == 0) {
                    idx = 8 * i + k;
                    stdc:printf(dsp[idx], 0);
                    stdc:printf(":%d\n", size_);
                }
            }
        }
    }
}

/* oddly, sizeof is not a constant. */
intptr small_bank_size() {
    return sizeof(SmallBank) + kNSmallBlocks32*32 + kNSmallBlocks32*sizeof(StringLiteral);
}

MediumBucket(
    intptr size_ = 0,
    DoubleCircularList free_blocks_
) {
    void init(intptr size) {
        size_ = size;
        free_blocks_.init();
    }
}

/*
medium bucket sizes:
    128, 256, 512, 1k, 2k,
    4k, 8k, 16k, 32k, 64k,
    128k, 256k, 512k
*/
const int kSmallestMediumBucket = 128;
const int kNMediumBuckets = 13;

MediumHeader(
    intptr prev_size_ = 0,
    DoubleCircularList chain_,
    intptr next_size_ = 0,
    uint8 user_data_[0],

    alias debug_str_ = chain_.prev_,
    alias free_ptr_ = chain_.next_,
    alias next_ = chain_.prev_
) {
    /*
    remove from the free list.
    mark the block in use.
    */
    void remove() {
        chain_.remove();
        debug_str_ = nullptr;
        free_ptr_ = nullptr;
    }

    void print_leaks() {
        block = ^self;
        while() {
            block_size = block^.next_size_;
            if (block_size == 0) {
                break;
            }
            if (block^.free_ptr_ == nullptr) {
                ds = <StringLiteral> <void^> block^.debug_str_;
                stdc:printf(ds, 0);
                stdc:printf(":%d\n", block_size);
            }
            block = <MediumHeader^> ^block^.user_data_[block_size];
        }
    }
}

/*
this is the number of huge sized blocks we can put into
a medium sized bank.
*/
const int kHugeBlocksInMediumBank = 8;

intptr medium_bank_size() {
    /*
    Nx:
        medium header
        huge block
    trailing medium header
    */
    intptr size = sizeof(MediumHeader) + kHuge;
    size *= kHugeBlocksInMediumBank;
    size += sizeof(MediumHeader);
    return size;
}

HugeHeader(
    DoubleCircularList chain_,
    StringLiteral debug_str_ = nullptr,
    intptr size_ = 0,
    uint8 user_data_[0]
) {
}

MemoryManager(
    /* small banks. */
    SmallBucket small32_,
    SmallBucket small64_,
    SmallBucket small128_,

    /*
    medium buckets.
    128, 256, 512, 1k, 2k,
    4k, 8k, 16k, 32k, 64k,
    128k, 256k, 512k
    */
    MediumBucket medium_[kNMediumBuckets],

    /* lists of banks. */
    MediumHeader^ medium_root_ = nullptr,
    DoubleCircularList huge_blocks_,

    /* configuration. */
    bool free_manager_memory_ = true,
    bool show_exit_report_ = false,

    /* debugging. */
    int64 nallocs_medium_ = 0,
    int64 nfrees_medium_ = 0,
    int64 nallocs_huge_ = 0,
    int64 nfrees_huge_ = 0,
    int64 dbg_errors_ = 0
) {
    _() {
        /* initialize the small buckets. */
        small32_.init(32);
        small64_.init(64);
        small128_.init(128);

        /* initialize the medium buckets. */
        intptr size = kSmallestMediumBucket;
        for (i : 0..kNMediumBuckets) {
            medium_[i].init(size);
            size *= 2;
        }

        /* init the list of huge banks. */
        huge_blocks_.init();
    }
    ~() {
    }

    /* dispatch to the appropriate allocator. */
    void^ alloc(
        intptr size,
        StringLiteral debug_str
    ) {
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
            return alloc_small(^small32_, debug_str);
        }
        if (size < 64) {
            return alloc_small(^small64_, debug_str);
        }
        if (size < 128) {
            return alloc_small(^small128_, debug_str);
        }

        /* round up the size. */
        size = (size + 0x0F) & ~0x0F;

        /* allocate a medium block. */
        if (size <= kHuge) {
            return alloc_medium(size, debug_str);
        }

        /* allocate a huge block. */
        return alloc_huge(size, debug_str);
    }

    /* allocate a small block from the bucket. */
    void^ alloc_small(
        mutable SmallBucket^ bucket,
        StringLiteral debug_str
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
            /* keep list. */
            bank^.next_ = bucket^.root_;
            bucket^.root_ = bank;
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

        /* set the debug string */
        dsp = <StringLiteral[]> ^bank^.user_data_[kNSmallBlocks32*32];
        dsp += idx;
        dsp^ = debug_str;

        /* return pointer to user data. */
        offset = 32 * idx;
        return ^bank^.user_data_[offset];
    }

    /* allocate a medium block. */
    void^ alloc_medium(
        intptr size,
        StringLiteral debug_str
    ) {
        nallocs_medium_++;

        /*
        sometimes a free block is bigger than huge.
        we must be able to split it.
        in which case it must be at least this big.
        */
        min_huge_size = size + sizeof(MediumHeader) + kSmallestMediumBucket;

        /* find an available block. */
        MediumHeader^ block = nullptr;
        MediumBucket^ bucket = nullptr;
        for (i : 0..kNMediumBuckets) {
            bucket = ^medium_[i];
            bucket_size = bucket^.size_;
            if (size > bucket_size) {
                continue;
            }
            first = bucket^.free_blocks_.first();
            if (first) {
                block = to_medium_header(first);

                /*
                ensure a huge block can be split.
                otherwise the allocated block will be larger than huge.
                and impropoerly free'd with stdc:free.
                which would be bad.
                bail and fallback to searching.
                */
                block_size = block^.next_size_;
                if (block_size > kHuge) {
                    if (block_size < min_huge_size) {
                        break;
                    }
                }
                return alloc_medium_block(block, size, debug_str);
            }
        }

        /* find the maybe bucket. */
        for (i : 1..kNMediumBuckets) {
            bucket = ^medium_[i];
            if (bucket^.size_ > size) {
                bucket = ^medium_[i-1];
                break;
            }
        }

        /* search for a big enough block. */
        stop = ^bucket^.free_blocks_;
        test = bucket^.free_blocks_.next_;
        while (test != stop) {
            block = to_medium_header(test);
            block_size = block^.next_size_;
            if (block_size >= size) {
                if (block_size <= kHuge || block_size >= min_huge_size) {
                    return alloc_medium_block(block, size, debug_str);
                }
            }
            test = test^.next_;
        }

        /* allocate a new medium bank. */
        bank_size = medium_bank_size();
        bank = <uint8[]> stdc:malloc(bank_size);
        if (bank == nullptr) {
            return nullptr;
        }

        /* write the previous header. */
        new_size = bank_size - 2*sizeof(MediumHeader);
        block = new(bank) MediumHeader;
        block^.prev_size_ = 0;
        block^.next_size_ = new_size;
        bucket^.free_blocks_.insert(^block^.chain_);

        /* write the trailing header. */
        bank += sizeof(MediumHeader) + new_size;
        next_block = new(bank) MediumHeader;
        next_block^.prev_size_ = new_size;
        next_block^.next_ = <DoubleCircularList^> <void^> medium_root_;
        next_block^.free_ptr_ = nullptr;
        next_block^.next_size_ = 0;

        /* save the bank in the list. */
        medium_root_ = block;

        /* return a newly created block. */
        return alloc_medium_block(block, size, debug_str);
    }

    /* allocate this medium block. */
    void^ alloc_medium_block(
        mutable MediumHeader^ block,
        intptr size,
        StringLiteral debug_str
    ) {
        /* remove from the free list. */
        block^.remove();
        block^.debug_str_ = <DoubleCircularList^> <void^> debug_str;

        /* split the block. */
        block_size = block^.next_size_;
        split_size = size + sizeof(MediumHeader) + kSmallestMediumBucket;
        if (block_size >= split_size) {
            split_block(block, size);
        }

        /* return pointer to the user data. */
        return ^block^.user_data_;
    }

    void split_block(
        mutable MediumHeader^ block,
        intptr size
    ) {
        /* size of new block. */
        new_size = block^.next_size_ - size - sizeof(MediumHeader);

        /* adjust this block header. */
        block^.next_size_ = size;

        /* create the new header. */
        uint8[] p = block^.user_data_;
        p += size;
        new_block = new(p) MediumHeader;
        new_block^.prev_size_ = size;
        new_block^.next_size_ = new_size;

        /* adjust the trailing header. */
        p += sizeof(MediumHeader) + new_size;
        trail_block = <MediumHeader^> p;
        trail_block^.prev_size_ = new_size;

        /* add the new block to the appropriate bucket. */
        add_medium_block_to_bucket(new_block);
    }

    /* allocate a huge block. */
    void^ alloc_huge(
        intptr size,
        StringLiteral debug_str
    ) {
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
        hdr^.debug_str_ = debug_str;
        hdr^.size_ = size;

        /* save it in the list. */
        huge_blocks_.insert(^hdr^.chain_);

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

        /* free small block. */
        small = <uint8[]> ptr;
        --small;
        if (small^ > 0) {
            free_small(ptr);
            return;
        }

        /* free medium block. */
        medium = <MediumHeader[]> ptr;
        --medium;
        if (medium^.next_size_ <= kHuge) {
            free_medium(medium);
            return;
        }

        /* free huge block. */
        free_huge(ptr);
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
        bucket = bank_to_bucket(bank^);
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

    /* free medium block. */
    void free_medium(
        mutable MediumHeader^ block
    ) {
        ++nfrees_medium_;

        /* find the previous block. */
        intptr p = block;
        p -= sizeof(MediumHeader) + block^.prev_size_;
        prev_block = <MediumHeader^> p;

        /* find the next block. */
        p = block;
        p += sizeof(MediumHeader) + block^.next_size_;
        next_block = <MediumHeader^> p;

        /* merge with the previous free block. */
        if (block^.prev_size_ && prev_block^.free_ptr_) {
            new_size = prev_block^.next_size_ + sizeof(MediumHeader) + block^.next_size_;
            prev_block^.remove();
            prev_block^.next_size_ = new_size;
            next_block^.prev_size_ = new_size;
            block = prev_block;
        }

        /* merge with the next free block. */
        if (next_block^.next_size_ && next_block^.free_ptr_) {
            new_size = block^.next_size_ + sizeof(MediumHeader) + next_block^.next_size_;
            next_block^.remove();
            block^.next_size_ = new_size;
            p = next_block;
            p += sizeof(MediumHeader) + next_block^.next_size_;
            far_block = <MediumHeader^> p;
            far_block^.prev_size_ = new_size;
        }

        /* add the block to the appropriate bucket. */
        add_medium_block_to_bucket(block);
    }

    /* free huge block. */
    void free_huge(void ^ptr) {
        ++nfrees_huge_;
        huge = <HugeHeader[]> ptr;
        --huge;
        huge^.chain_.remove();
        stdc:free(huge);
    }

    /* find the right small bucket for the small bank. */
    SmallBucket^ bank_to_bucket(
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

    /* convert a chain pointer to the medium header enclosing it. */
    MediumHeader^ to_medium_header(
        DoubleCircularList^ chain
    ) {
        intptr p = chain;
        p -= sizeof(intptr);
        block = <MediumHeader^> p;
        return block;
    }

    /* add a newly freed medium block to the appropriate bucket. */
    void add_medium_block_to_bucket(
        mutable MediumHeader^ block
    ) {
        block_size = block^.next_size_;
        for (i : 1..kNMediumBuckets) {
            bucket = ^medium_[i];
            if (bucket^.size_ > block_size) {
                bucket = ^medium_[i-1];
                bucket^.free_blocks_.insert(^block^.chain_);
                return;
            }
        }
        bucket = ^medium_[kNMediumBuckets-1];
        bucket^.free_blocks_.insert(^block^.chain_);
    }

    void show_exit_report(bool enabled) {
        show_exit_report_ = enabled;
    }

    void free_manager_memory(bool enabled) {
        free_manager_memory_ = enabled;
    }

    void exit() {
        if (show_exit_report_) {
            print();
        }
        if (free_manager_memory_) {
            free_banks_all();
        }
    }

    /*
    free all of the small and medium banks.
    free any huge blocks the author didn't.
    */
    void free_banks_all() {
        small32_.free_banks();
        small64_.free_banks();
        small128_.free_banks();
        free_banks_medium();
        free_banks_huge();
    }

    void free_banks_medium() {
        MediumHeader^ next = nullptr;
        for (bank = medium_root_) (bank) {
            bank = next;
        } {
            p = <intptr> bank;
            p += medium_bank_size();
            p -= sizeof(MediumHeader);
            next = <MediumHeader^> p;
            next = <MediumHeader^> <void^> next^.next_;

            bank^.~();
            stdc:free(bank);
        }
    }

    void free_banks_huge() {
        DoubleCircularList^ next = nullptr;
        for (
            elem = huge_blocks_.next_
        ) (elem != ^huge_blocks_) {
            elem = next;
        } {
            next = elem^.next_;
            huge = <HugeHeader^> <void^> elem;
            huge^.~();
            stdc:free(huge);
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

        if (leaked32 > 0) {
            small32_.print_leaks();
        }
        if (leaked64 > 0) {
            small64_.print_leaks();
        }
        if (leaked128 > 0) {
            small128_.print_leaks();
        }
        if (leaked_medium > 0) {
            print_leaks_medium();
        }
        if (leaked_huge > 0) {
            print_leaks_huge();
        }
    }

    void print_leaks_medium() {
        for (bank = medium_root_) (bank) {
            p = <intptr> bank;
            p += medium_bank_size();
            p -= sizeof(MediumHeader);
            bank = <MediumHeader^> p;
            bank = <MediumHeader^> <void^> bank^.next_;
        } {
            bank^.print_leaks();
        }
    }

    void print_leaks_huge() {
        for (
            elem = huge_blocks_.next_
        ) (elem != ^huge_blocks_) {
            elem = elem^.next_;
        } {
            huge = <HugeHeader^> <void^> elem;
            stdc:printf(huge^.debug_str_, 0);
            stdc:printf(":%d\n", huge^.size_);
        }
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
    g_mm^.exit();

    /* free the memory manager memory. */
    g_mm^.~();
    stdc:free(g_mm);
    g_mm = nullptr;
}

/* allocate raw memory. */
void^ alloc(intptr size) {
    return g_mm^.alloc(size, nullptr);
}

/* allocate raw memory. */
void^ alloc(intptr size, (const char)[] debug_str) {
    return g_mm^.alloc(size, debug_str);
}

/* free memory allocated by alloc. */
void free(void^ ptr) {
    g_mm^.free(ptr);
}

void show_exit_report(bool enabled) {
    g_mm^.show_exit_report(enabled);
}

void free_manager_memory(bool enabled) {
    g_mm^.free_manager_memory(enabled);
}

}
} /* slids:memory */
