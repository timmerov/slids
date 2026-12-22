/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
test algorithms.
*/

/*
claude says:
covers countof (arrays, a tuple array, Vector, String) and quicksort (order
shapes, 1 and 2 elements, float64 / char / int8 / uint64 above 2^63,
Vector<int>, Vector<String>, an empty Vector, arrays of classes with op<,
and Tracked, whose live count must be unchanged by the sort), and
quicksort(container, ^less) with a function pointer comparator: S deduces
from less's signature (int by value, Item^ / Tracked^ as a pointer to a
class). every comparator sorts DESCENDING, so the output proves the pointer,
not op<, did the ordering.
an array of a TU-local class (Item, Tracked) instantiates HERE, not in the
library, which could not spell it. a const container is rejected: here for a
local element type, in the instantiation stage for a header-visible
one (a demand keeps the buried const, as a call does).
math:abs<int> and math:max<int> are PREBUILT: libslids.o ships them (linpro.sl
uses them), so this directory's instantiation stage must leave them out (else
"multiple definition" at link); min<int>, clamp<int> and abs<int8> are not in
libslids.o, so the stage must build them (else "undefined reference"). this
pin holds only while linpro.sl keeps using abs<int> / max<int>.
select returns one of two values: every primitive kind, pointers to const and to mutable, a tuple, String
and a TU-local class. unlike ?: it is a call, so BOTH arguments are evaluated.
DEFERRED (commented out in main):
- countof(int[2][3]): algorithm.slh's `T=[N]` arm matches one dimension
  only, so a 2-D array falls into ClassSet and fails on size(). What it
  should return is undecided.
- select of two live Strings leaves the picked one EMPTY: a return moves its value
  even when that is the caller's object behind a reference. a compiler bug,
  not select's: math:min / max / clamp are written the same way.
*/

import+ slids.algorithm;
import slids.string;
import slids.vector;
alias slids;

/* a small class ordered by op<. */
Item(int key_ = 0) {
    bool const op<(Item^ rhs) {
        return key_ < rhs^.key_;
    }
}

/* counts live instances: sorting must neither lose nor duplicate one. */
global int g_live = 0;

Tracked(int key_ = 0) {
    _() { ++g_live; }
    ~() { --g_live; }
    bool const op<(Tracked^ rhs) {
        return key_ < rhs^.key_;
    }
}

/* descending comparators for quicksort(container, ^less). */
bool int_desc(int a, int b) {
    return b < a;
}

bool item_desc(Item^ a, Item^ b) {
    return b^.key_ < a^.key_;
}

bool tracked_desc(Tracked^ a, Tracked^ b) {
    return b^.key_ < a^.key_;
}

/* counts calls: select evaluates both of its value arguments. */
global int g_calls = 0;

int counted(int x) {
    ++g_calls;
    return x;
}

void show_int5(int a[5]) {
    String s = "";
    for (x : a) {
        s = s + " " + x;
    }
    println(s);
}

int32 main() {
    println(String + "---countof---");
    {
        int a5[5] = (1, 2, 3, 4, 5);
        println(String + "int[5] = " + countof(a5));
        int a1[1] = (7);
        println(String + "int[1] = " + countof(a1));
        Item items[3];
        println(String + "Item[3] = " + countof(items));
        (int, int) pairs[4] = ((1, 2), (3, 4), (5, 6), (7, 8));
        println(String + "(int, int)[4] = " + countof(pairs));
        /* DEFERRED: multi-dimensional countof (see claude says). */
        //int grid[2][3] = ((1, 2, 3), (4, 5, 6));
        //println(String + "int[2][3] = " + countof(grid));
        Vector<int> v;
        v.resize(3);
        println(String + "Vector<int> = " + countof(v));
        String str = "hello";
        println(String + "String = " + countof(str));
    }

    println(String + "---quicksort int[5]---");
    {
        int r[5] = (3, 5, 1, 4, 2);
        quicksort(r);
        show_int5(r);
        int s[5] = (1, 2, 3, 4, 5);
        quicksort(s);
        show_int5(s);
        int v[5] = (5, 4, 3, 2, 1);
        quicksort(v);
        show_int5(v);
        int e[5] = (7, 7, 7, 7, 7);
        quicksort(e);
        show_int5(e);
        int d[5] = (2, 1, 2, 1, 2);
        quicksort(d);
        show_int5(d);
    }

    println(String + "---quicksort small---");
    {
        int one[1] = (9);
        quicksort(one);
        println(String + "one: " + one[0]);
        int two[2] = (9, 8);
        quicksort(two);
        println(String + "two: " + two[0] + " " + two[1]);
    }

    println(String + "---quicksort types---");
    {
        float64 f[4] = (2.5, -1.25, 0.0, 1.5);
        quicksort(f);
        println(String + "float64: " + f[0] + " " + f[1] + " " + f[2] + " " + f[3]);
        char c[4] = ('d', 'a', 'c', 'b');
        quicksort(c);
        println(String + "char: " + c[0] + c[1] + c[2] + c[3]);
        int8 n[4] = (5, -128, 127, -1);
        quicksort(n);
        println(String + "int8: " + n[0] + " " + n[1] + " " + n[2] + " " + n[3]);
        /* above 2^63: the comparison must be unsigned. */
        uint64 u[3] = (18446744073709551615, 1, 9223372036854775808);
        quicksort(u);
        println(String + "uint64: " + u[0] + " " + u[1] + " " + u[2]);
    }

    println(String + "---quicksort Vector---");
    {
        Vector<int> vi;
        vi.resize(5);
        vi[0] = 3; vi[1] = 1; vi[2] = 4; vi[3] = 1; vi[4] = 5;
        quicksort(vi);
        String s = "Vector<int>:";
        for (x : vi) {
            s = s + " " + x;
        }
        println(s);

        Vector<String> vs;
        vs.resize(4);
        vs[0] = "pear"; vs[1] = "apple"; vs[2] = "fig"; vs[3] = "banana";
        quicksort(vs);
        String t = "Vector<String>:";
        for (String^ x : vs) {
            t = t + " " + x^;
        }
        println(t);

        Vector<int> empty;
        quicksort(empty);
        println(String + "empty: " + empty.size());
    }

    println(String + "---quicksort classes---");
    {
        Item items[4];
        items[0].key_ = 30; items[1].key_ = 10; items[2].key_ = 40; items[3].key_ = 20;
        quicksort(items);
        println(String + "Item: " + items[0].key_ + " " + items[1].key_ + " "
            + items[2].key_ + " " + items[3].key_);
    }
    {
        Tracked tr[5];
        tr[0].key_ = 5; tr[1].key_ = 2; tr[2].key_ = 4; tr[3].key_ = 1; tr[4].key_ = 3;
        println(String + "live before: " + g_live);
        quicksort(tr);
        println(String + "live after: " + g_live);
        println(String + "Tracked: " + tr[0].key_ + " " + tr[1].key_ + " "
            + tr[2].key_ + " " + tr[3].key_ + " " + tr[4].key_);
    }

    println(String + "---quicksort less---");
    {
        int r[5] = (3, 5, 1, 4, 2);
        quicksort(r, ^int_desc);
        show_int5(r);
        Vector<int> vi;
        vi.resize(5);
        vi[0] = 3; vi[1] = 1; vi[2] = 4; vi[3] = 1; vi[4] = 5;
        quicksort(vi, ^int_desc);
        String s = "Vector<int>:";
        for (x : vi) {
            s = s + " " + x;
        }
        println(s);
        Item items[4];
        items[0].key_ = 30; items[1].key_ = 10; items[2].key_ = 40; items[3].key_ = 20;
        quicksort(items, ^item_desc);
        println(String + "Item: " + items[0].key_ + " " + items[1].key_ + " "
            + items[2].key_ + " " + items[3].key_);
    }
    {
        Tracked tr[5];
        tr[0].key_ = 5; tr[1].key_ = 2; tr[2].key_ = 4; tr[3].key_ = 1; tr[4].key_ = 3;
        println(String + "live before: " + g_live);
        quicksort(tr, ^tracked_desc);
        println(String + "live after: " + g_live);
        println(String + "Tracked: " + tr[0].key_ + " " + tr[1].key_ + " "
            + tr[2].key_ + " " + tr[3].key_ + " " + tr[4].key_);
    }
    println(String + "live at end: " + g_live);

    println(String + "---math templates, prebuilt---");
    {
        int ai = -5;
        int8 a8 = -6;
        println(String + "abs<int>: " + math:abs(ai));
        println(String + "max<int>: " + math:max(3, 7));
        println(String + "min<int>: " + math:min(3, 7));
        println(String + "clamp<int>: " + math:clamp(12, 0, 10));
        println(String + "abs<int8>: " + math:abs(a8));
    }

    println(String + "---select---");
    {
        int a = 3;
        int b = 7;
        println(String + "int: " + select(true, a, b) + " " + select(false, a, b));
        println(String + "condition: " + select(a < b, a, b) + " " + select(b < a, a, b));
        println(String + "literal: " + select(true, 1, 2) + " " + select(false, 1, 2));
        println(String + "nested: " + select(a < b, select(false, 10, 20), 30));
        int8 m = -128;
        int8 n = 127;
        println(String + "int8: " + select(true, m, n) + " " + select(false, m, n));
        uint64 u = 18446744073709551615;
        uint64 v = 1;
        println(String + "uint64: " + select(true, u, v) + " " + select(false, u, v));
        float64 f = 2.5;
        float64 g = -1.25;
        println(String + "float64: " + select(true, f, g) + " " + select(false, f, g));
        println(String + "char: " + select(true, 'y', 'n') + select(false, 'y', 'n'));
        println(String + "bool: " + select(true, true, false) + " " + select(false, true, false));

        /* a pointer to const: the result refers to the picked variable. */
        (const int)^ pa = ^a;
        (const int)^ pb = ^b;
        (const int)^ p = select(false, pa, pb);
        println(String + "pointer: " + p^ + " " + (p == pb));
        (const char)[] on = "on";
        (const char)[] off = "off";
        println(String + "char[]: " + select(true, on, off) + " " + select(false, on, off));
        /* a pointer to mutable: writing through the result reaches the variable. */
        int^ q = select(false, ^a, ^b);
        println(String + "mutable pointer: " + q^ + " " + (q == ^b));
        q^ = 8;
        println(String + "written through: " + a + " " + b);

        /* a call, not ?: - both arguments are evaluated. */
        int c = select(true, counted(5), counted(6));
        println(String + "both evaluated: " + c + " " + g_calls);
    }
    {
        (int, char) t = (1, 'a');
        (int, char) u = (2, 'b');
        w = select(false, t, u);
        println(String + "tuple: " + w[0] + " " + w[1]);

        String yes = "yes";
        String no = "no";
        String picked = select(true, yes, no);
        println(String + "String: " + picked + " " + select(false, yes, no));
        /* DEFERRED: select empties the caller's strings (see claude says). */
        //println(String + "String kept: " + yes + " " + no);
        println(String + "String temps: " + select(false, String + "a" + 1, String + "b" + 2));
    }
    {
        Tracked x(11);
        Tracked y(12);
        Tracked z = select(false, x, y);
        println(String + "Tracked: " + z.key_ + " kept " + x.key_ + " " + y.key_);
        println(String + "live during: " + g_live);
        const Tracked^ ccx = ^x;
        const Tracked^ ccy = ^y;
        println(String + "Tracked const: " + select(false, ccx^, ccy^).key_);
        z = select(true, x, y);
        println(String + "Tracked assigned: " + z.key_);
        println(String + "live during: " + g_live);
    }
    println(String + "live at end: " + g_live);

    return 0;
}

/* countof needs an array or a class with size(). */
//-EXPECT-ERROR: countof
//int32 neg_countof_int() {
//    int x = 3;
//    return <int32> countof(x);
//}

/* countof's class specialization calls size(). */
//-EXPECT-ERROR: size
//NoSize(int x_ = 0) { }
//int32 neg_countof_nosize() {
//    NoSize ns;
//    return <int32> countof(ns);
//}

/* quicksort compares elements with op<. */
//-EXPECT-ERROR: <
//NoLess(int x_ = 0) { }
//void neg_sort_noless() {
//    NoLess arr[2];
//    quicksort(arr);
//}

/* quicksort writes its container, so a const one is rejected. The elements are a
   TU-local class so the instance builds HERE, where the runner can see the error
   (a const int[3] is demanded from the library and rejected in ITS build). */
//-EXPECT-ERROR: Cannot write to a const value
//void neg_sort_const() {
//    const Item arr[2] = ((2), (1));
//    quicksort(arr);
//}

/* the comparator's parameters must accept the elements. */
//-EXPECT-ERROR: Cannot implicitly cast 'int' to '(const Item)^'
//void neg_sort_less_mismatch() {
//    int arr[2] = (2, 1);
//    quicksort(arr, ^item_desc);
//}

/* select's two values must be the same type. */
//-EXPECT-ERROR: select
//int neg_select_mixed() {
//    String s = "a";
//    return select(true, 1, s);
//}

/* the picked value is transferred out, so its class must allow that. */
//-EXPECT-ERROR: Variables of type 'NoCopy' are not
//NoCopy(int x_ = 0) {
//    op=(NoCopy^ rhs) = delete;
//    op<--(mutable NoCopy^ rhs) = delete;
//}
//int neg_select_nocopy() {
//    NoCopy a;
//    NoCopy b;
//    NoCopy c = select(true, a, b);
//    return c.x_;
//}
