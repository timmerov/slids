/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
test loop over range.

    for ( var : range ) { body }

var and range are required.
body may be empty.
parentheses and curly brackets are required.

a range is:

    start .. cmp end op step

start, end, step are range-expressions compatible with var.
cmp is optional, < (default) > <= >= !=
step is optional. default is +1 except for > >=. then it's -1.
op is optional. valid operations: + - * / << >>

a range-expression is a unary-expression.
for documentation purposes, it's a constant, a variable,
or a parenthesized expression.

examples:

    0..10
    0..<=10
    10..>0-1
    begin..end+step
    (3*x)..(4*x)+(y/2)
    1..<=256<<1

there are no checks for infinite loops.
this may change in the future.

ranges where start and end are constants and
the first condition test is false is a compile error.

desugars to:

    for (
        type var = start,
        type _$end = end,
        type _$step = step
    ) (
        var cmp _$end
    ) {
        var = var op _$step;
    } {
        body
    }

start, end, step are evaluated once at the start of the loop.

the loop variable may be inferred from the common type of the range types.

for the purposes of shadowing variables, there are 3 scopes counting the
enclosing scope:
normal local variable shadowing rules for scopes apply to these scopes.

    |--enclosing---------------|
    { for (var : range) {body} }
                        |body|
          |--loop-var--------|

notes:
does cmp == make any sense?
does op % & | ^ && || ^^ make any sense?
lean no.
*/

/* basic ascending range, default cmp `<` step `+1`: body sees 0..n-1. */
import slids.string;
alias slids;

int sum_range(int n) {
    int s = 0;
    for (int i : 0..n) {
        s = s + i;
    }
    return s;
}

/* inclusive upper bound via `<=`. */
int sum_incl(int n) {
    int s = 0;
    for (int i : 0..<=n) {
        s = s + i;
    }
    return s;
}

/* descending: `>` cmp with a `-` step. */
int sum_down(int n) {
    int s = 0;
    for (int i : n..>0-1) {
        s = s + i;
    }
    return s;
}

/* `<<` step — count the powers of two up to n inclusive. */
int powers(int n) {
    int c = 0;
    for (int i : 1..<=n<<1) {
        c = c + 1;
    }
    return c;
}

/* `*` step. */
int mul_step(int n) {
    int c = 0;
    for (int i : 1..<=n*3) {
        c = c + 1;
    }
    return c;
}

/* parenthesized compound bounds + step. */
int parens(int x, int y) {
    int c = 0;
    for (int i : (3*x)..(4*x)+(y/2)) {
        c = c + 1;
    }
    return c;
}

/* variable bounds + variable step (not constant -> no empty-range check). */
int var_bounds(int lo, int hi, int by) {
    int c = 0;
    for (int i : lo..hi+by) {
        c = c + 1;
    }
    return c;
}

/* a constant range whose first test is TRUE is valid (not flagged). */
int const_range() {
    int s = 0;
    for (int i : 0..5) {
        s = s + i;
    }
    return s;
}

/* an empty body still parses and runs the loop. */
int empty_body_range(int n) {
    int last = 0;
    for (int i : 0..n) {
    }
    return last;
}

/* break exits a ranged-for. */
int range_break(int n) {
    int last = 0;
    for (int i : 0..100) {
        if (i >= n) {
            break;
        }
        last = i;
    }
    return last;
}

/* continue jumps to the update, so the loop var still advances (else it would
   spin) — sum the odds in [0,n). */
int range_continue(int n) {
    int s = 0;
    for (int i : 0..n) {
        if (i % 2 == 0) {
            continue;
        }
        s = s + i;
    }
    return s;
}

/* `/` step with `>=` cmp (descending by integer halving). */
int div_step(int n) {
    int c = 0;
    for (int i : n..>=1/2) {
        c = c + 1;
    }
    return c;
}

/* `>>` step with `>=` cmp. */
int shr_step(int n) {
    int c = 0;
    for (int i : n..>=1>>1) {
        c = c + 1;
    }
    return c;
}

/* `!=` cmp (valid — loops while i != end). */
int ne_cmp(int n) {
    int s = 0;
    for (int i : 0..!=n) {
        s = s + i;
    }
    return s;
}

/* a float range. */
int float_range() {
    int c = 0;
    for (float f : 0.0..1.0+0.25) {
        c = c + 1;
    }
    return c;
}

/* a char range. */
int char_range() {
    int c = 0;
    for (char ch : 'a'..'e') {
        c = c + 1;
    }
    return c;
}

/* boundary: start == end with `<=` iterates once (a valid constant range). */
int boundary_le() {
    int c = 0;
    for (int i : 5..<=5) {
        c = c + 1;
    }
    return c;
}

/* a unary-minus operand (negative start). */
int unary_operand(int n) {
    int c = 0;
    for (int i : -n..0) {
        c = c + 1;
    }
    return c;
}

int five() {
    return 5;
}

/* a call as a range bound (evaluated once into the hidden _$end). */
int call_operand() {
    int s = 0;
    for (int i : 0..five()) {
        s = s + i;
    }
    return s;
}

/* nested ranged-fors. */
int nested_range(int rows, int cols) {
    int total = 0;
    for (int r : 0..rows) {
        for (int c : 0..cols) {
            total = total + 1;
        }
    }
    return total;
}

/* PPID in a bound — evaluated once at loop start (n bumps once, not per pass). */
int ppid_operand(int n) {
    int c = 0;
    for (int i : 0..n++) {
        c = c + 1;
    }
    return c * 10 + n;
}

/* a typeless ranged loop var — its type is the common type of the range
   expressions (every one of them int here). */
int range_typeless(int n) {
    int s = 0;
    for (i : 0..n) {
        s = s + i;
    }
    return s;
}

/* a typeless ranged loop var whose name is already in scope reuses that local;
   after the loop it holds the last iterated value (n - here the loop stops once
   row reaches n, so row == n). */
int range_typeless_reuse(int n) {
    int row = 99;
    for (row : 0..n) {
    }
    return row;
}

/* a typeless char range — the loop var infers `char` from the start literal, so
   the synthesized `var = var + step` stays char. */
int range_typeless_char() {
    int c = 0;
    for (ch : 'a'..'e') {
        c = c + 1;
    }
    return c;
}

/* typeless with an inclusive `<=` bound. */
int range_typeless_incl(int n) {
    int s = 0;
    for (i : 0..<=n) {
        s = s + i;
    }
    return s;
}

/* typeless with an `op step` clause (end = n, step = *3). */
int range_typeless_step(int n) {
    int c = 0;
    for (i : 1..<=n*3) {
        c = c + 1;
    }
    return c;
}

/* typeless over int64 bounds — the loop var infers int64 from `start`, and the
   synthesized `_$end` takes the loop var's type (matching an explicit range). */
int range_typeless_wide(int64 lo, int64 hi) {
    int c = 0;
    for (i : lo..hi) {
        c = c + 1;
    }
    return c;
}

/* typeless over an ALIASED bound type — the loop var infers `Span` from `start`
   and the end bound coerces to it; the alias stays transparent through the
   ranged-for type-flow. */
alias Span = int64;
int range_typeless_alias(Span lo, Span hi) {
    int c = 0;
    for (i : lo..hi) {
        c = c + 1;
    }
    return c;
}

/* THE COMMON-TYPE RULE: a typeless loop var takes the common type of the range
   expressions, not the type of `start` alone. Here the literal start widens into
   the bound's intptr, so `i` is intptr — inferring int from the literal instead
   would reject the bound as a narrowing. */
int range_typeless_common(intptr sz) {
    int c = 0;
    for (i : 0..sz) {
        c = c + 1;
    }
    return c;
}

/* the STEP is a range expression too, so it joins the common type: an int64 step
   widens the loop var even though both bounds are int. */
int range_typeless_common_step(int n, int64 by) {
    int c = 0;
    for (i : 1..<=n+by) {
        c = c + 1;
    }
    return c;
}

/* the inferred SPELLING, pinned: `intptr` SURVIVES the common type rather than
   flattening to int64 — an operand's explicit width name wins. */
void range_typeless_common_spell(intptr sz) {
    for (i : 0..sz) {
        println(String + "common spell = " + ##type(i));
        break;
    }
}

/* a labeled break from the inner loop exits the OUTER ranged-for. */
int range_labeled_break() {
    int c = 0;
    for (int a : 0..3) {
        for (int b : 0..3) {
            c = c + 1;
            if (b == 1) {
                break scan;
            }
        }
    } :scan;
    return c;
}

/* a numbered break exits both ranged-fors at once. */
int range_numbered_break() {
    int c = 0;
    for (int a : 0..3) {
        for (int b : 0..3) {
            c = c + 1;
            if (b == 1) {
                break 2;
            }
        }
    }
    return c;
}

/* a labeled continue restarts the OUTER ranged-for. */
int range_labeled_continue() {
    int c = 0;
    for (int a : 0..3) {
        for (int b : 0..3) {
            if (b == 1) {
                continue outer;
            }
            c = c + 1;
        }
    } :outer;
    return c;
}

/* nested TYPELESS ranged-fors — each synthesized `_$end` is minted per loop in
   desugar, so the inner bound can't clobber the outer's. */
int nested_typeless_range(int a, int b) {
    int total = 0;
    for (i : 0..a) {
        for (j : 0..b) {
            total = total + 1;
        }
    }
    return total;
}

/* a PRE-increment in a bound — bumped once at loop start (like the post-inc case,
   but the bumped value IS the bound). n=5 -> bound 6, 6 iterations, n ends 6. */
int ppid_pre_operand(int n) {
    int c = 0;
    for (int i : 0..++n) {
        c = c + 1;
    }
    return c * 10 + n;
}

/* an explicit int64-typed loop var over int64 bounds. */
int range_int64_typed(int64 lo, int64 hi) {
    int c = 0;
    for (int64 i : lo..hi) {
        c = c + 1;
    }
    return c;
}

/* a runtime-empty non-constant range (lo > hi) iterates zero times — no compile
   error, since the bounds aren't constants. */
int range_runtime_empty(int lo, int hi) {
    int c = 0;
    for (int i : lo..hi) {
        c = c + 1;
    }
    return c;
}

/* the bounds need only be COMPATIBLE with the loop var, not the same type — a
   char bound widens into an int var: 97..'e'(101) -> 4. */
int range_char_bound() {
    int c = 0;
    for (int i : 97..'e') {
        c = c + 1;
    }
    return c;
}

/* the reverse widening — an int bound into an int64 var. */
int range_int_bound_wide(int n) {
    int c = 0;
    for (int64 i : 0..n) {
        c = c + 1;
    }
    return c;
}

/* a ranged-for NESTED in a DIFFERENT short form (array inner): each lowering
   mints its own state. i in 0..2 over (1,2,3): 6*1 + 6*2 = 18. */
int nested_range_array() {
    int arr[3] = (1, 2, 3);
    int s = 0;
    for (i : 0..2) {
        for (a : arr) {
            s = s + a * (i + 1);
        }
    }
    return s;
}

/* a switch inside a ranged-for body: switch is transparent — a naked break
   exits the LOOP, a naked continue continues it. 0 counts, 1 continues,
   2 counts, 3 breaks: 0 + 2 = 2. */
int range_switch() {
    int s = 0;
    for (i : 0..10) {
        switch (i) {
            3: { break; }
            1: { continue; }
            default: { s = s + i; }
        }
    }
    return s;
}

/* the body declares its own `i` (frame 3) shadowing the loop var (frame 1):
   the read BEFORE the declaration sees the loop var, the read after sees the
   local. 0+1+2 + 3*5 = 18. */
int range_shadow() {
    int s = 0;
    for (i : 0..3) {
        s = s + i;
        int i = 5;
        s = s + i;
    }
    return s;
}

/* the DEFAULT STEP counts DOWN for `>` — digits pin the order: 4,3,2,1. */
int down_default_gt(int n) {
    int s = 0;
    for (int i : n..>0) {
        s = s * 10 + i;
    }
    return s;
}

/* ...and for `>=`, which includes the end: 4,3,2. */
int down_default_ge(int n) {
    int s = 0;
    for (int i : n..>=2) {
        s = s * 10 + i;
    }
    return s;
}

/* constant descending bounds pass the empty-range check. */
int down_default_const() {
    int s = 0;
    for (int i : 5..>0) {
        s = s * 10 + i;
    }
    return s;
}

/* a typeless loop var. */
int down_default_typeless(int n) {
    int s = 0;
    for (i : n..>=1) {
        s = s * 10 + i;
    }
    return s;
}

/* unsigned: the default SUBTRACTS 1, it never forms a -1. */
int down_default_unsigned(uint n) {
    int c = 0;
    for (uint i : n..>0) {
        c = c + 1;
    }
    return c;
}

/* char: 'e','d','c','b'. */
int down_default_char() {
    int c = 0;
    for (char ch : 'e'..>'a') {
        c = c + 1;
    }
    return c;
}

/* float: 2.5, 1.5, 0.5. */
int down_default_float() {
    int c = 0;
    for (float f : 2.5..>0.0) {
        c = c + 1;
    }
    return c;
}

/* the ascending float default: 0.0, 1.0, 2.0. */
int up_default_float() {
    int c = 0;
    for (float f : 0.0..3.0) {
        c = c + 1;
    }
    return c;
}

/* a negative end is an operand, not a step: 3 down to -3. */
int down_default_negative_end() {
    int c = 0;
    for (int i : 3..>=-3) {
        c = c + 1;
    }
    return c;
}

/* an explicit step wins over the default: `+1` under `>` counts UP. */
int down_explicit_up(int n) {
    int s = 0;
    for (int i : n..>0+1) {
        if (i == n + 3) {
            break;
        }
        s = s * 10 + i;
    }
    return s;
}

/* a bare FIELD as the loop variable: the loop drives the field itself, so a method
   called from the body sees each value and the field keeps the final value. */
FieldLoop(int i_ = 7, int8 b_ = 0, char c_ = 0, float f_ = 0.0, int sum_ = 0) {
    void add() { sum_ = sum_ * 10 + i_; }
    int up(int n) {
        sum_ = 0;
        for (i_ : 0..n) { add(); }
        return sum_ * 10 + i_;
    }
    int down(int n) {
        sum_ = 0;
        for (i_ : n..>0) { add(); }
        return sum_ * 10 + i_;
    }
    int stepped(int n, int k) {
        sum_ = 0;
        for (i_ : 1..<=n*k) { add(); }
        return sum_;
    }
    int broken(int n) {
        for (i_ : 0..n) {
            if (i_ == 1) { continue; }
            if (i_ == 3) { break; }
        }
        return i_;
    }
    /* the end is evaluated ONCE, after the field takes the start: 0..1. */
    int own_bound() {
        int count = 0;
        i_ = 4;
        for (i_ : 0..(i_ + 1)) { ++count; }
        return count;
    }
    int kinds() {
        int count = 0;
        for (b_ : 0..3) { ++count; }
        for (c_ : 'a'..<='d') { ++count; }
        for (f_ : 0.0..2.0) { ++count; }
        return count;
    }
    /* a TYPED loop variable is a fresh local; the field is untouched. */
    int typed() {
        i_ = 7;
        int s = 0;
        for (int i_ : 0..4) { s = s + i_; }
        return s * 10 + self.i_;
    }
    /* a local shadows the field: the local is reused. */
    int local_wins() {
        i_ = 7;
        int s = 0;
        {
            int i_ = 0;
            for (i_ : 0..4) { s = s + i_; }
        }
        return s * 10 + i_;
    }
}
/* an INHERITED field drives the loop the same way. */
FieldLoop : FieldLoopDer() {
    int inherited(int n) {
        sum_ = 0;
        for (i_ : 0..n) { add(); }
        return sum_ * 10 + i_;
    }
}

int32 main() {
    println(String + "sum_range(5) = " + sum_range(5));        // 10
    println(String + "sum_incl(5) = " + sum_incl(5));          // 15
    println(String + "sum_down(4) = " + sum_down(4));          // 10
    println(String + "powers(256) = " + powers(256));          // 9
    println(String + "mul_step(27) = " + mul_step(27));        // 4
    println(String + "parens(2, 2) = " + parens(2, 2));        // 2
    println(String + "var_bounds(0, 10, 2) = " + var_bounds(0, 10, 2));    // 5
    println(String + "const_range() = " + const_range());      // 10
    println(String + "empty_body_range(5) = " + empty_body_range(5));      // 0
    println(String + "range_break(5) = " + range_break(5));    // 4
    println(String + "range_continue(6) = " + range_continue(6));          // 9
    println(String + "div_step(100) = " + div_step(100));      // 7
    println(String + "shr_step(256) = " + shr_step(256));      // 9
    println(String + "ne_cmp(5) = " + ne_cmp(5));              // 10
    println(String + "float_range() = " + float_range());      // 4
    println(String + "char_range() = " + char_range());        // 4
    println(String + "boundary_le() = " + boundary_le());      // 1
    println(String + "unary_operand(3) = " + unary_operand(3));            // 3
    println(String + "call_operand() = " + call_operand());    // 10
    println(String + "nested_range(3, 4) = " + nested_range(3, 4));        // 12
    println(String + "ppid_operand(5) = " + ppid_operand(5));  // 56
    println(String + "range_typeless(5) = " + range_typeless(5));              // 10
    println(String + "range_typeless_reuse(7) = " + range_typeless_reuse(7));  // 7
    println(String + "range_typeless_char() = " + range_typeless_char());      // 4
    println(String + "range_typeless_incl(5) = " + range_typeless_incl(5));    // 15
    println(String + "range_typeless_step(27) = " + range_typeless_step(27));  // 4
    println(String + "range_typeless_wide(2, 7) = " + range_typeless_wide(2, 7));  // 5
    println(String + "range_typeless_alias(2, 7) = " + range_typeless_alias(2, 7));  // 5
    println(String + "range_labeled_break() = " + range_labeled_break());      // 2
    println(String + "range_numbered_break() = " + range_numbered_break());    // 2
    println(String + "range_labeled_continue() = " + range_labeled_continue());  // 3
    println(String + "nested_typeless_range(3, 4) = " + nested_typeless_range(3, 4));  // 12
    println(String + "ppid_pre_operand(5) = " + ppid_pre_operand(5));          // 66
    println(String + "range_int64_typed(2, 7) = " + range_int64_typed(2, 7));  // 5
    println(String + "range_runtime_empty(5, 0) = " + range_runtime_empty(5, 0));  // 0
    println(String + "range_char_bound() = " + range_char_bound());            // 4
    println(String + "range_int_bound_wide(5) = " + range_int_bound_wide(5));  // 5
    println(String + "range_typeless_common(4) = " + range_typeless_common(4));            // 4
    println(String + "range_typeless_common_step(10, 2) = " + range_typeless_common_step(10, 2));  // 5
    range_typeless_common_spell(3);                                                        // intptr
    println(String + "nested_range_array() = " + nested_range_array());  // 18
    println(String + "range_switch() = " + range_switch());              // 2
    println(String + "range_shadow() = " + range_shadow());              // 18
    println(String + "down_default_gt(4) = " + down_default_gt(4));  // 4321
    println(String + "down_default_ge(4) = " + down_default_ge(4));  // 432
    println(String + "down_default_const() = " + down_default_const());  // 54321
    println(String + "down_default_typeless(4) = " + down_default_typeless(4));  // 4321
    println(String + "down_default_unsigned(4) = " + down_default_unsigned(4));  // 4
    println(String + "down_default_char() = " + down_default_char());  // 4
    println(String + "down_default_float() = " + down_default_float());  // 3
    println(String + "up_default_float() = " + up_default_float());  // 3
    println(String + "down_default_negative_end() = " + down_default_negative_end());  // 7
    println(String + "down_explicit_up(4) = " + down_explicit_up(4));  // 456
    FieldLoop fl;
    println(String + "field up(4) = " + fl.up(4));              // 1234
    println(String + "field down(4) = " + fl.down(4));          // 43210
    println(String + "field stepped(9, 3) = " + fl.stepped(9, 3));  // 139
    println(String + "field broken(9) = " + fl.broken(9));      // 3
    println(String + "field own_bound() = " + fl.own_bound());  // 1
    println(String + "field kinds() = " + fl.kinds());          // 9
    println(String + "field typed() = " + fl.typed());          // 67
    println(String + "field local_wins() = " + fl.local_wins());  // 67
    /* an ITERATOR is a scalar: it walks an array by address. */
    int walk[4] = (1, 2, 3, 4);
    int walked = 0;
    for (int[] p : ^walk[0]..^walk[3]) { walked = walked * 10 + p^; }
    println(String + "iterator range = " + walked);             // 123
    FieldLoopDer fld;
    println(String + "field inherited(3) = " + fld.inherited(3));  // 123
    return 0;
}

/*
negatives — one //-block uncommented per run.
*/

/* a constant empty range (5 < 0 is false) — the body can never run. */
//-EXPECT-ERROR: Invalid range.
//int neg_range_empty() {
//    for (int i : 5..0) {
//        println(String + i);
//    }
//    return 0;
//}

/* constant empty range via `>` (0 > 10 is false). */
//-EXPECT-ERROR: Invalid range.
//int neg_range_gt() {
//    for (int i : 0..>10) {
//        println(String + i);
//    }
//    return 0;
//}

/* constant empty range via `!=` (0 != 0 is false). */
//-EXPECT-ERROR: Invalid range.
//int neg_range_ne() {
//    for (int i : 0..!=0) {
//        println(String + i);
//    }
//    return 0;
//}

/* constant empty range via `<=` (5 <= 4 is false). */
//-EXPECT-ERROR: Invalid range.
//int neg_range_le() {
//    for (int i : 5..<=4) {
//        println(String + i);
//    }
//    return 0;
//}

/* constant empty range via `>=` (0 >= 10 is false). */
//-EXPECT-ERROR: Invalid range.
//int neg_range_ge() {
//    for (int i : 0..>=10) {
//        println(String + i);
//    }
//    return 0;
//}

/* boundary: 5 < 5 is false -> empty. */
//-EXPECT-ERROR: Invalid range.
//int neg_range_boundary() {
//    for (int i : 5..<5) {
//        println(String + i);
//    }
//    return 0;
//}

/* a constant float empty range (0.0 < -1.0 is false). */
//-EXPECT-ERROR: Invalid range.
//int neg_range_float() {
//    for (float f : 0.0..-1.0) {
//        println(String + f);
//    }
//    return 0;
//}

/* a typeless empty range is flagged the same as an explicit one. */
//-EXPECT-ERROR: Invalid range.
//int neg_range_typeless_empty() {
//    for (i : 5..0) {
//        println(String + i);
//    }
//    return 0;
//}

/* an EXPLICITLY-typed loop var pins the type, so a wider bound still narrows. The
   common-type rule reaches only the INFERRING form — that is the one with a type
   left to choose. (Its typeless twin, `for (i : 0..hi)`, now infers int64 from the
   common type of the range expressions and compiles: range_typeless_common.) */
//-EXPECT-ERROR: Cannot implicitly narrow 'int64' to 'int'; use an explicit type conversion.
//int neg_range_explicit_narrow(int64 hi) {
//    for (int i : 0..hi) {
//        println(String + i);
//    }
//    return 0;
//}

/* `==` is not a valid range comparator (only < <= > >= != are). */
//-EXPECT-ERROR: Invalid range comparator
//int neg_range_eqeq() {
//    for (int i : 0..==5) {
//        println(String + i);
//    }
//    return 0;
//}

/* `%` is not a valid range step operator (only + - * / << >> are). */
//-EXPECT-ERROR: Invalid range step operator
//int neg_range_mod_step() {
//    for (int i : 0..<=10 % 2) {
//        println(String + i);
//    }
//    return 0;
//}

/* a bitwise `&` step operator is rejected the same way. */
//-EXPECT-ERROR: Invalid range step operator
//int neg_range_and_step() {
//    for (int i : 0..<=10 & 2) {
//        println(String + i);
//    }
//    return 0;
//}

/* a logical `&&` step operator is rejected the same way. */
//-EXPECT-ERROR: Invalid range step operator
//int neg_range_andand_step() {
//    for (int i : 0..<=10 && 2) {
//        println(String + i);
//    }
//    return 0;
//}

/* a fresh typed loop var lives in the loop's own frame — gone after the loop. */
//-EXPECT-ERROR: Unresolved identifier 'i'.
//int neg_range_var_scope(int n) {
//    int s = 0;
//    for (int i : 0..n) {
//        s = s + i;
//    }
//    return s + i;
//}

/* a constant empty range over a FIELD loop variable is flagged the same way. */
//-EXPECT-ERROR: Invalid range.
//NegFieldEmpty(int i_ = 0) {
//    void run() {
//        for (i_ : 5..0) { println(String + i_); }
//    }
//}

/* a field loop variable keeps its declared type, so a wider bound narrows. */
//-EXPECT-ERROR: Cannot implicitly narrow 'int64' to 'int'; use an explicit type conversion.
//NegFieldNarrow(int i_ = 0) {
//    void run(int64 hi) {
//        for (i_ : 0..hi) { println(String + i_); }
//    }
//}

/* a bare class name is not a loop variable. */
//-EXPECT-ERROR: Cannot assign to class 'NegClassVar'.
//NegClassVar(int i_ = 0) { }
//int neg_class_var() {
//    for (NegClassVar : 0..3) { println("dead"); }
//    return 0;
//}

/* the loop variable must be a scalar or a reference: a reused CLASS local is
   rejected, op=(int) or not. */
//-EXPECT-ERROR: 'k' has type 'NegK'; the for-loop variable must be a scalar or a reference.
//NegK(int v_ = 0) { op=(int x) { v_ = x; } }
//int neg_range_class_reuse() {
//    NegK k;
//    for (k : 0..3) { println("dead"); }
//    return 0;
//}

/* ...a declared class... */
//-EXPECT-ERROR: 'k' has type 'NegK'; the for-loop variable must be a scalar or a reference.
//NegK(int v_ = 0) { op=(int x) { v_ = x; } }
//int neg_range_class_typed() {
//    for (NegK k : 0..3) { println("dead"); }
//    return 0;
//}

/* ...a reused tuple... */
//-EXPECT-ERROR: 't' has type '(int, int)'; the for-loop variable must be a scalar or a reference.
//int neg_range_tuple_reuse() {
//    (int, int) t = (1, 2);
//    for (t : 0..3) { println("dead"); }
//    println(String + t[0]);
//    return 0;
//}

/* ...a type inferred from class bounds... */
//-EXPECT-ERROR: 'k' has type 'NegK'; the for-loop variable must be a scalar or a reference.
//NegK(int v_ = 0) { op=(int x) { v_ = x; } }
//int neg_range_class_inferred() {
//    NegK a;
//    NegK b;
//    for (k : a..b) { println("dead"); }
//    return 0;
//}

/* ...and a class-typed FIELD. */
//-EXPECT-ERROR: 'k_' has type 'NegK'; the for-loop variable must be a scalar or a reference.
//NegK(int v_ = 0) { op=(int x) { v_ = x; } }
//NegHolder(NegK k_) {
//    void run() {
//        for (k_ : 0..3) { println("dead"); }
//    }
//}
