/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
algorithm library.

template implementations.
*/

import slids.algorithm;

/* slids namespace */
slids {

/*
return the number of elements in an array.
*/
intptr countof<T=[N]>(T arg) {
    return N;
}

/*
return the size of a container class.
the class must define a size() method.
*/
intptr countof<T=ClassSet>(T arg) {
    return arg.size();
}

/*
quicksort an array or a container class.
a container class must be index-able.
ie it must implement the index operator: op[].
the contained type must be comparable by less-than.
ie a contained class must implement op<.
*/
void quicksort<T>(mutable T container) {

    /*
    the countof template works for arrays and classes
    that implement a size() method.
    */
    sz = countof<T>(container);
    subsort(0, sz-1);

    void subsort(intptr first, intptr last) {
        /* done */
        if (first >= last) {
            return;
        }

        /* grab the pivot. */
        pivot = container[first];

        /* loop. */
        limit = first;
        scan = last;
        while {
            /*
            small values stay in place.
            big values move to the end.
            */
            value = container[scan];
            if (pivot < value) {
                --scan;
            } else {
                container[limit] = value;
                ++limit;
                container[scan] = container[limit];
            }
        } (limit < scan);

        /* place the pivot at the correct place. */
        container[scan] = pivot;

        /* recurse. */
        subsort(first, scan-1);
        subsort(scan+1, last);
    }
}

/*
quicksort an array or a container class.
a container class must be index-able.
ie it must implement the index operator: op[].
the contained type must be compatible with the
parameters to the less-than function.
*/
void quicksort<T,S>(
    mutable T container,
    bool less(S a, S b)^
) {
    /*
    the countof template works for arrays and classes
    that implement a size() method.
    */
    sz = countof<T>(container);
    subsort(0, sz-1);

    void subsort(intptr first, intptr last) {
        /* done */
        if (first >= last) {
            return;
        }

        /* grab the pivot. */
        pivot = container[first];

        /* loop. */
        limit = first;
        scan = last;
        while {
            /*
            small values stay in place.
            big values move to the end.
            */
            value = container[scan];
            if (less^(pivot, value)) {
                --scan;
            } else {
                container[limit] = value;
                ++limit;
                container[scan] = container[limit];
            }
        } (limit < scan);

        /* place the pivot at the correct place. */
        container[scan] = pivot;

        /* recurse. */
        subsort(first, scan-1);
        subsort(scan+1, last);
    }
}

/*
select operator.
since we don't have ?:.
*/
T select<T>(bool b, T if_true, T if_false) {
    if (b) {
        return if_true;
    }
    return if_false;
}

} /* slids */

/* math namespace */
math {

/* abs template */
T abs<T>(T a) {
    if (a < 0) {
        return - a;
    }
    return a;
}

/* min template */
T min<T>(T a, T b) {
    if (a < b) {
        return a;
    }
    return b;
}

/* max template */
T max<T>(T a, T b) {
    if (b < a) {
        return a;
    }
    return b;
}

/* clamp template */
T clamp<T>(T x, T lo, T hi) {
    if (x < lo) {
        return lo;
    }
    if (hi < x) {
        return hi;
    }
    return x;
}

} /* math */
