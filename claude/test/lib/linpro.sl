/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
test libslids' linear programming implementation.
*/

/*
claude says:
each block builds a small integer program, runs solve() then solve_integral(),
and prints solved_, get_minimum() (the minimized sum of the user variables),
and get_value() of each variable. the expected values were worked by hand:
- integral: the relaxation is already integral, no branching.
- strict: gt/lt rows tighten by one (x > 3 is x >= 4).
- both sides: constants and variables on both sides of the relation.
- one branch: 2x + 2y >= 3 relaxes to 1.5, integral minimum 2 (x + y = 2).
- parity: x == y (two rows) and x + y >= 3 relaxes to 3, integral 4. the
  stop value (3) is never reached, so the search runs to the end.
- two fractions: 2x >= 3 and 2y >= 5 relax to 4, integral 5 (x 2, y 3).
- infeasible: x <= 2 and x >= 5. solved_ false, everything reads -1.
- unused: a variable in no row is 0.
- vote: the header's example. Z 77 with ab = ba = 0 and xa + xb = 77;
  (33,44) and (34,43) are both optimal.
- is_costly false leaves a variable out of the z sum (integral spells the
  default true explicitly for y):
  - free: x + s >= 5, s <= 3, only x costly. z 2, x 2, s 3.
  - parity fixed: the parity rows with only h costly. z 2, h 2, s 2. the
    relaxation is 1.5, so the stop value (2) is reached.
  - no cost: x >= 2, x not costly. z 0, x 2.
  - free still integral: 2s >= 3, x - s >= 0, only x costly. both relax to
    1.5; z 2, x 2, s 2. a free variable is still made integral.
- threshold: solve_integral(t) looks for a z strictly below t.
  - one branch (z 2): t 3 solves z 2; t 2, 1, 0 fail.
  - parity (z 4): t 5 solves z 4; t 4 fails.
  - vote (z 77): t 78 solves z 77; t 77 fails.
  - infeasible: t 10 fails.
  - root integral (x >= 3, y >= 2, z 5): t 6 solves z 5; t 5 fails. the
    relaxation is already integral, so only the root check can reject it.
- reset: one LP reused for parity (z 4), then infeasible, then integral
  (z 5). each matches its fresh-LP result above.
- equals: == rows. the row variable is identically zero.
  - exact: x == 3, y >= 2. z 5, x 3, y 2.
  - both sides: x + 1 == y + 4, y >= 1. x = y + 3. z 5, x 4, y 1.
  - two rows: x + y == 5, x - y == 1. z 5, x 3, y 2.
  - sum: x + y == 4, x >= 1, y >= 1. z 4; the split is not unique.
  - parity: x == y, x + y >= 3. relaxes to 1.5 each, integral z 4,
    x 2, y 2. branches, so solve() and simplify() run again on the copies.
  - fractional: 2x == 3 has no integer x. solved false.
  - infeasible: x == 2, x >= 5. solved false.
- bounds: simplify derives variable bounds from the rows before solving.
  - fixed: x >= 2, x <= 2, x + y >= 5. x shifts to lo 2 cap 0, its column
    is removed. z 5, x 2, y 3.
  - zero: x <= 0, x + y >= 3. x cap 0, its column is removed. z 3, x 0, y 3.
  - derived low: x + y >= 8, y <= 3, y not costly. y <= 3 gives x >= 5.
    z 5, x 5, y 3.
  - chain: y >= 4, x - y >= 0, x <= 5. y >= 4 and y <= 5 then give x >= 4.
    z 8, x 4, y 4.
  - irrelevant: x <= 4, y <= 3, x + y <= 10, x + y >= 5. x + y <= 10 can
    never fail and is removed; x >= 2 and y >= 1 are derived. z 5; the
    split is not unique.
  - irrelevant positive: x + y >= -3, x >= 1. the first row is removed.
    z 1, x 1, y 0.
  - infeasible sum: x >= 2, y >= 2, x + y <= 3. solved false.
  - infeasible derived: x <= 4, x - y >= 6. solved false.
the expected values below were checked by trying every point.
- branches: solve_branches.
  - scaled: the same rows times 1 and times 49999 have the same answer,
    z 3 at a 1, b 0, c 1. scaling keeps the gomory cuts out.
  - cap: x <= 1 forces y to its cap. z 1, x 1, y 2.
  - ceil past cap: x + y >= 3.5 but the caps sum to 3. solved false.
  - both ways: relaxes to 2.75, integral 3; (1,2) and (2,1) are both optimal.
  - no integer in range: x + y is in 3.1..3.9. solved false.
  - gap: no x, y gives 7x + 5y = 16. solved false.
  - cost never integral: no point fits. must stop, solved false.
- coins: the fewest coins for an exact total. taking the biggest coin first
  gives 3 coins for 6 from 1, 3, 4; the answer is 2. 29 is the largest total
  6, 10, 15 can't make. threshold 4 finds the 3 coins, threshold 3 fails.
- cover: a ring of n needs n/2 rounded up. odd rings relax to n/2.
- state: every state but overflow. a fractional solution has z rounded up and
  no variable values.
- accessors: names, bounds, and an unknown variable.
- cost var: rows on the cost itself, a floor and an infeasible ceiling.
- expr: repeated terms, subtracting an expression, a minus right after
  LP:Expr, dividing.
- sweep: 500 random programs against trying every point. a mismatch prints
  its case. scale 997 multiplies every row; the answers are the same.
*/

import slids.linpro;
import slids.string;
alias slids;

void report(
    LP^ lp
) {
    println(String + "solved: " + (lp^.get_state() == LP:State:kSolvedIntegral) + " z: " + lp^.get_minimum());
}

void report_var(
    LP^ lp,
    String^ name,
    LP:Var^ var
) {
    println(String + " " + name + " = " + lp^.get_value(var));
}

void test_integral() {
    println("---integral: x >= 3, y >= 2---");
    LP lp;
    x = lp.add_var("X");
    y = lp.add_var("Y", true);
    lp.add_row(LP:Expr + x + LP:gte + 3);
    lp.add_row(LP:Expr + y + LP:gte + 2);
    lp.solve();
    lp.solve_integral();
    report(lp);
    report_var(lp, "x", x);
    report_var(lp, "y", y);
}

void test_strict() {
    println("---strict: x > 3, x < 10---");
    LP lp;
    x = lp.add_var("X");
    lp.add_row(LP:Expr + x + LP:gt + 3);
    lp.add_row(LP:Expr + x + LP:lt + 10);
    lp.solve();
    lp.solve_integral();
    report(lp);
    report_var(lp, "x", x);
}

void test_both_sides() {
    println("---both sides: 5 + x - y >= 9, y >= 1 + 0---");
    LP lp;
    x = lp.add_var("X");
    y = lp.add_var("Y");
    lp.add_row(LP:Expr + 5 + x - y + LP:gte + 9);
    lp.add_row(LP:Expr + y + LP:gte + 1 + 0);
    lp.solve();
    lp.solve_integral();
    report(lp);
    report_var(lp, "x", x);
    report_var(lp, "y", y);
}

void test_one_branch() {
    println("---one branch: 2x + 2y >= 3---");
    LP lp;
    x = lp.add_var("X");
    y = lp.add_var("Y");
    lp.add_row((LP:Expr = x)*2 + (LP:Expr = y)*2 + LP:gte + 3);
    lp.solve();
    lp.solve_integral();
    report(lp);
    sum = lp.get_value(x) + lp.get_value(y);
    println(String + " x + y = " + sum);
}

void test_parity() {
    println("---parity: x == y, x + y >= 3---");
    LP lp;
    x = lp.add_var("X");
    y = lp.add_var("Y");
    lp.add_row(LP:Expr + x - y + LP:gte + 0);
    lp.add_row(LP:Expr + x - y + LP:lte + 0);
    lp.add_row(LP:Expr + x + y + LP:gte + 3);
    lp.solve();
    lp.solve_integral();
    report(lp);
    report_var(lp, "x", x);
    report_var(lp, "y", y);
}

void test_two_fractions() {
    println("---two fractions: 2x >= 3, 2y >= 5---");
    LP lp;
    x = lp.add_var("X");
    y = lp.add_var("Y");
    lp.add_row((LP:Expr = x)*2 + LP:gte + 3);
    lp.add_row((LP:Expr = y)*2 + LP:gte + 5);
    lp.solve();
    lp.solve_integral();
    report(lp);
    report_var(lp, "x", x);
    report_var(lp, "y", y);
}

void test_infeasible() {
    println("---infeasible: x <= 2, x >= 5---");
    LP lp;
    x = lp.add_var("X");
    lp.add_row(LP:Expr + x + LP:lte + 2);
    lp.add_row(LP:Expr + x + LP:gte + 5);
    lp.solve();
    lp.solve_integral();
    report(lp);
    report_var(lp, "x", x);
}

void test_unused() {
    println("---unused: x >= 2, w in no row---");
    LP lp;
    x = lp.add_var("X");
    w = lp.add_var("W");
    lp.add_row(LP:Expr + x + LP:gte + 2);
    lp.solve();
    lp.solve_integral();
    report(lp);
    report_var(lp, "x", x);
    report_var(lp, "w", w);
}

void test_vote() {
    println("---vote: the header example---");
    LP lp;
    xa = lp.add_var("XA");
    xb = lp.add_var("XB");
    ab = lp.add_var("AB");
    ba = lp.add_var("BA");
    a = 90;
    b = 80;
    w = 100;
    x = 200;
    baw = 40;
    xaw = 150;
    /* a beats w and x. */
    lp.add_row(LP:Expr + a - ab + ba + xa + LP:gte + w);
    lp.add_row(LP:Expr + a - ab + ba + xa + LP:gte + x - xa - xb);
    /* b beats w and x. */
    lp.add_row(LP:Expr + b + ab - ba + xb + LP:gte + w);
    lp.add_row(LP:Expr + b + ab - ba + xb + LP:gte + x - xa - xb);
    /* limit x to a,b votes. */
    lp.add_row(LP:Expr + xa + xb + LP:lte + xaw);
    /* limit a to b votes. */
    lp.add_row(LP:Expr + ab + LP:lte + a);
    /* limit b to a votes. */
    lp.add_row(LP:Expr + ba + LP:lte + baw);
    lp.solve();
    lp.solve_integral();
    report(lp);
    report_var(lp, "xa", xa);
    report_var(lp, "xb", xb);
    report_var(lp, "ab", ab);
    report_var(lp, "ba", ba);
}

void test_free() {
    println("---free: x + s >= 5, s <= 3, s not costly---");
    LP lp;
    x = lp.add_var("X");
    s = lp.add_var("S", false);
    lp.add_row(LP:Expr + x + s + LP:gte + 5);
    lp.add_row(LP:Expr + s + LP:lte + 3);
    lp.solve();
    lp.solve_integral();
    report(lp);
    report_var(lp, "x", x);
    report_var(lp, "s", s);
}

void test_parity_fixed() {
    println("---parity fixed: h == s, h + s >= 3, s not costly---");
    LP lp;
    h = lp.add_var("H");
    s = lp.add_var("S", false);
    lp.add_row(LP:Expr + h - s + LP:gte + 0);
    lp.add_row(LP:Expr + h - s + LP:lte + 0);
    lp.add_row(LP:Expr + h + s + LP:gte + 3);
    lp.solve();
    lp.solve_integral();
    report(lp);
    report_var(lp, "h", h);
    report_var(lp, "s", s);
}

void test_no_cost() {
    println("---no cost: x >= 2, x not costly---");
    LP lp;
    x = lp.add_var("X", false);
    lp.add_row(LP:Expr + x + LP:gte + 2);
    lp.solve();
    lp.solve_integral();
    report(lp);
    report_var(lp, "x", x);
}

void test_free_integral() {
    println("---free still integral: 2s >= 3, x - s >= 0, s not costly---");
    LP lp;
    x = lp.add_var("X");
    s = lp.add_var("S", false);
    lp.add_row((LP:Expr = s)*2 + LP:gte + 3);
    lp.add_row(LP:Expr + x - s + LP:gte + 0);
    lp.solve();
    lp.solve_integral();
    report(lp);
    report_var(lp, "x", x);
    report_var(lp, "s", s);
}

void test_reset() {
    LP lp;

    println("---reset 1: x == y, x + y >= 3---");
    x = lp.add_var("X");
    y = lp.add_var("Y");
    lp.add_row(LP:Expr + x - y + LP:gte + 0);
    lp.add_row(LP:Expr + x - y + LP:lte + 0);
    lp.add_row(LP:Expr + x + y + LP:gte + 3);
    lp.solve();
    lp.solve_integral();
    report(lp);
    report_var(lp, "x", x);
    report_var(lp, "y", y);

    println("---reset 2: x <= 2, x >= 5---");
    lp.reset();
    x = lp.add_var("X");
    lp.add_row(LP:Expr + x + LP:lte + 2);
    lp.add_row(LP:Expr + x + LP:gte + 5);
    lp.solve();
    lp.solve_integral();
    report(lp);
    report_var(lp, "x", x);

    println("---reset 3: x >= 3, y >= 2---");
    lp.reset();
    x = lp.add_var("X");
    y = lp.add_var("Y");
    lp.add_row(LP:Expr + x + LP:gte + 3);
    lp.add_row(LP:Expr + y + LP:gte + 2);
    lp.solve();
    lp.solve_integral();
    report(lp);
    report_var(lp, "x", x);
    report_var(lp, "y", y);
}

void test_equals() {
    {
        println("---equals exact: x == 3, y >= 2---");
        LP lp;
        x = lp.add_var("X");
        y = lp.add_var("Y");
        lp.add_row(LP:Expr + x + LP:eq + 3);
        lp.add_row(LP:Expr + y + LP:gte + 2);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "x", x);
        report_var(lp, "y", y);
    }
    {
        println("---equals both sides: x + 1 == y + 4, y >= 1---");
        LP lp;
        x = lp.add_var("X");
        y = lp.add_var("Y");
        lp.add_row(LP:Expr + x + 1 + LP:eq + y + 4);
        lp.add_row(LP:Expr + y + LP:gte + 1);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "x", x);
        report_var(lp, "y", y);
    }
    {
        println("---equals two rows: x + y == 5, x - y == 1---");
        LP lp;
        x = lp.add_var("X");
        y = lp.add_var("Y");
        lp.add_row(LP:Expr + x + y + LP:eq + 5);
        lp.add_row(LP:Expr + x - y + LP:eq + 1);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "x", x);
        report_var(lp, "y", y);
    }
    {
        println("---equals sum: x + y == 4, x >= 1, y >= 1---");
        LP lp;
        x = lp.add_var("X");
        y = lp.add_var("Y");
        lp.add_row(LP:Expr + x + y + LP:eq + 4);
        lp.add_row(LP:Expr + x + LP:gte + 1);
        lp.add_row(LP:Expr + y + LP:gte + 1);
        lp.solve();
        lp.solve_integral();
        report(lp);
        sum = lp.get_value(x) + lp.get_value(y);
        println(String + " x + y = " + sum);
    }
    {
        println("---equals parity: x == y, x + y >= 3---");
        LP lp;
        x = lp.add_var("X");
        y = lp.add_var("Y");
        lp.add_row(LP:Expr + x + LP:eq + y);
        lp.add_row(LP:Expr + x + y + LP:gte + 3);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "x", x);
        report_var(lp, "y", y);
    }
    {
        println("---equals fractional: 2x == 3---");
        LP lp;
        x = lp.add_var("X");
        lp.add_row((LP:Expr = x)*2 + LP:eq + 3);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "x", x);
    }
    {
        println("---equals infeasible: x == 2, x >= 5---");
        LP lp;
        x = lp.add_var("X");
        lp.add_row(LP:Expr + x + LP:eq + 2);
        lp.add_row(LP:Expr + x + LP:gte + 5);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "x", x);
    }
}

void test_bounds() {
    {
        println("---bounds fixed: x >= 2, x <= 2, x + y >= 5---");
        LP lp;
        x = lp.add_var("X");
        y = lp.add_var("Y");
        lp.add_row(LP:Expr + x + LP:gte + 2);
        lp.add_row(LP:Expr + x + LP:lte + 2);
        lp.add_row(LP:Expr + x + y + LP:gte + 5);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "x", x);
        report_var(lp, "y", y);
    }
    {
        println("---bounds zero: x <= 0, x + y >= 3---");
        LP lp;
        x = lp.add_var("X");
        y = lp.add_var("Y");
        lp.add_row(LP:Expr + x + LP:lte + 0);
        lp.add_row(LP:Expr + x + y + LP:gte + 3);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "x", x);
        report_var(lp, "y", y);
    }
    {
        println("---bounds derived low: x + y >= 8, y <= 3, y not costly---");
        LP lp;
        x = lp.add_var("X");
        y = lp.add_var("Y", false);
        lp.add_row(LP:Expr + x + y + LP:gte + 8);
        lp.add_row(LP:Expr + y + LP:lte + 3);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "x", x);
        report_var(lp, "y", y);
    }
    {
        println("---bounds chain: y >= 4, x - y >= 0, x <= 5---");
        LP lp;
        x = lp.add_var("X");
        y = lp.add_var("Y");
        lp.add_row(LP:Expr + y + LP:gte + 4);
        lp.add_row(LP:Expr + x - y + LP:gte + 0);
        lp.add_row(LP:Expr + x + LP:lte + 5);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "x", x);
        report_var(lp, "y", y);
    }
    {
        println("---bounds irrelevant: x <= 4, y <= 3, x + y <= 10, x + y >= 5---");
        LP lp;
        x = lp.add_var("X");
        y = lp.add_var("Y");
        lp.add_row(LP:Expr + x + LP:lte + 4);
        lp.add_row(LP:Expr + y + LP:lte + 3);
        lp.add_row(LP:Expr + x + y + LP:lte + 10);
        lp.add_row(LP:Expr + x + y + LP:gte + 5);
        lp.solve();
        lp.solve_integral();
        report(lp);
        sum = lp.get_value(x) + lp.get_value(y);
        println(String + " x + y = " + sum);
    }
    {
        println("---bounds irrelevant positive: x + y >= -3, x >= 1---");
        LP lp;
        x = lp.add_var("X");
        y = lp.add_var("Y");
        lp.add_row(LP:Expr + x + y + LP:gte - 3);
        lp.add_row(LP:Expr + x + LP:gte + 1);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "x", x);
        report_var(lp, "y", y);
    }
    {
        println("---bounds infeasible sum: x >= 2, y >= 2, x + y <= 3---");
        LP lp;
        x = lp.add_var("X");
        y = lp.add_var("Y");
        lp.add_row(LP:Expr + x + LP:gte + 2);
        lp.add_row(LP:Expr + y + LP:gte + 2);
        lp.add_row(LP:Expr + x + y + LP:lte + 3);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "x", x);
        report_var(lp, "y", y);
    }
    {
        println("---bounds infeasible derived: x <= 4, x - y >= 6---");
        LP lp;
        x = lp.add_var("X");
        y = lp.add_var("Y");
        lp.add_row(LP:Expr + x + LP:lte + 4);
        lp.add_row(LP:Expr + x - y + LP:gte + 6);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "x", x);
        report_var(lp, "y", y);
    }
}

void threshold_one_branch(
    int threshold
) {
    println(String + "---threshold " + threshold + ": 2x + 2y >= 3---");
    LP lp;
    x = lp.add_var("X");
    y = lp.add_var("Y");
    lp.add_row((LP:Expr = x)*2 + (LP:Expr = y)*2 + LP:gte + 3);
    lp.solve();
    lp.solve_integral(threshold);
    report(lp);
}

void threshold_parity(
    int threshold
) {
    println(String + "---threshold " + threshold + ": x == y, x + y >= 3---");
    LP lp;
    x = lp.add_var("X");
    y = lp.add_var("Y");
    lp.add_row(LP:Expr + x - y + LP:gte + 0);
    lp.add_row(LP:Expr + x - y + LP:lte + 0);
    lp.add_row(LP:Expr + x + y + LP:gte + 3);
    lp.solve();
    lp.solve_integral(threshold);
    report(lp);
}

void threshold_vote(
    int threshold
) {
    println(String + "---threshold " + threshold + ": the header example---");
    LP lp;
    xa = lp.add_var("XA");
    xb = lp.add_var("XB");
    ab = lp.add_var("AB");
    ba = lp.add_var("BA");
    lp.add_row(LP:Expr + 90 - ab + ba + xa + LP:gte + 100);
    lp.add_row(LP:Expr + 90 - ab + ba + xa + LP:gte + 200 - xa - xb);
    lp.add_row(LP:Expr + 80 + ab - ba + xb + LP:gte + 100);
    lp.add_row(LP:Expr + 80 + ab - ba + xb + LP:gte + 200 - xa - xb);
    lp.add_row(LP:Expr + xa + xb + LP:lte + 150);
    lp.add_row(LP:Expr + ab + LP:lte + 90);
    lp.add_row(LP:Expr + ba + LP:lte + 40);
    lp.solve();
    lp.solve_integral(threshold);
    report(lp);
}

void threshold_infeasible(
    int threshold
) {
    println(String + "---threshold " + threshold + ": x <= 2, x >= 5---");
    LP lp;
    x = lp.add_var("X");
    lp.add_row(LP:Expr + x + LP:lte + 2);
    lp.add_row(LP:Expr + x + LP:gte + 5);
    lp.solve();
    lp.solve_integral(threshold);
    report(lp);
}

void threshold_root_integral(
    int threshold
) {
    println(String + "---threshold " + threshold + ": x >= 3, y >= 2---");
    LP lp;
    x = lp.add_var("X");
    y = lp.add_var("Y");
    lp.add_row(LP:Expr + x + LP:gte + 3);
    lp.add_row(LP:Expr + y + LP:gte + 2);
    lp.solve();
    lp.solve_integral(threshold);
    report(lp);
}

void test_threshold() {
    threshold_one_branch(3);
    threshold_one_branch(2);
    threshold_one_branch(1);
    threshold_one_branch(0);
    threshold_parity(5);
    threshold_parity(4);
    threshold_vote(78);
    threshold_vote(77);
    threshold_infeasible(10);
    threshold_root_integral(6);
    threshold_root_integral(5);
}

void test_branches() {
    {
        println("---branch scaled 1: 5a + 5b + 2c <= 10, z - a + 4c >= 6, z + 3a - b - c >= 5---");
        LP lp;
        z = lp.add_var("Z");
        a = lp.add_var("A", false);
        b = lp.add_var("B", false);
        c = lp.add_var("C", false);
        lp.add_row(LP:Expr + (LP:Expr = a)*5 + (LP:Expr = b)*5 + (LP:Expr = c)*2 + LP:lte + 10);
        lp.add_row(LP:Expr + z - a + (LP:Expr = c)*4 + LP:gte + 6);
        lp.add_row(LP:Expr + z + (LP:Expr = a)*3 - b - c + LP:gte + 5);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "z", z);
        report_var(lp, "a", a);
        report_var(lp, "b", b);
        report_var(lp, "c", c);
    }
    {
        println("---branch scaled 49999: the same rows times 49999---");
        LP lp;
        z = lp.add_var("Z");
        a = lp.add_var("A", false);
        b = lp.add_var("B", false);
        c = lp.add_var("C", false);
        k = 49999;
        lp.add_row(LP:Expr + (LP:Expr = a)*(5*k) + (LP:Expr = b)*(5*k) + (LP:Expr = c)*(2*k) + LP:lte + 10*k);
        lp.add_row(LP:Expr + (LP:Expr = z)*(1*k) - (LP:Expr = a)*(1*k) + (LP:Expr = c)*(4*k) + LP:gte + 6*k);
        lp.add_row(LP:Expr + (LP:Expr = z)*(1*k) + (LP:Expr = a)*(3*k) - (LP:Expr = b)*(1*k) - (LP:Expr = c)*(1*k) + LP:gte + 5*k);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "z", z);
        report_var(lp, "a", a);
        report_var(lp, "b", b);
        report_var(lp, "c", c);
    }
    {
        println("---branch cap: 2x + 3y >= 8, x <= 1, y not costly, y <= 2---");
        LP lp;
        x = lp.add_var("X");
        y = lp.add_var("Y", false);
        lp.add_row(LP:Expr + (LP:Expr = x)*2 + (LP:Expr = y)*3 + LP:gte + 8);
        lp.add_row(LP:Expr + x + LP:lte + 1);
        lp.add_row(LP:Expr + y + LP:lte + 2);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "x", x);
        report_var(lp, "y", y);
    }
    {
        println("---branch ceil past cap: 2x + 2y >= 7, x <= 1, y <= 2---");
        LP lp;
        x = lp.add_var("X");
        y = lp.add_var("Y");
        lp.add_row(LP:Expr + (LP:Expr = x)*2 + (LP:Expr = y)*2 + LP:gte + 7);
        lp.add_row(LP:Expr + x + LP:lte + 1);
        lp.add_row(LP:Expr + y + LP:lte + 2);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "x", x);
        report_var(lp, "y", y);
    }
    {
        println("---branch both ways: 3x + 5y >= 11, 5x + 3y >= 11---");
        LP lp;
        x = lp.add_var("X");
        y = lp.add_var("Y");
        lp.add_row(LP:Expr + (LP:Expr = x)*3 + (LP:Expr = y)*5 + LP:gte + 11);
        lp.add_row(LP:Expr + (LP:Expr = x)*5 + (LP:Expr = y)*3 + LP:gte + 11);
        lp.solve();
        lp.solve_integral();
        report(lp);
    }
    {
        println("---branch no integer in range: 10x + 10y >= 31, 10x + 10y <= 39---");
        LP lp;
        x = lp.add_var("X");
        y = lp.add_var("Y");
        lp.add_row(LP:Expr + (LP:Expr = x)*10 + (LP:Expr = y)*10 + LP:gte + 31);
        lp.add_row(LP:Expr + (LP:Expr = x)*10 + (LP:Expr = y)*10 + LP:lte + 39);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "x", x);
        report_var(lp, "y", y);
    }
    {
        println("---branch gap: 7x + 5y >= 16, 7x + 5y <= 16, x <= 5, y <= 5---");
        LP lp;
        x = lp.add_var("X");
        y = lp.add_var("Y");
        lp.add_row(LP:Expr + (LP:Expr = x)*7 + (LP:Expr = y)*5 + LP:gte + 16);
        lp.add_row(LP:Expr + (LP:Expr = x)*7 + (LP:Expr = y)*5 + LP:lte + 16);
        lp.add_row(LP:Expr + x + LP:lte + 5);
        lp.add_row(LP:Expr + y + LP:lte + 5);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "x", x);
        report_var(lp, "y", y);
    }
    {
        /* used to raise the cost forever. every row is scaled by 997. */
        println("---branch cost never integral: -5a + 3b + 7c >= 4, 2a + b - 2c >= -5, -3a + 4b >= -1, 6a - 3b - 4c >= 11, all <= 6---");
        LP lp;
        a = lp.add_var("A");
        b = lp.add_var("B");
        c = lp.add_var("C", false);
        k = 997;
        lp.add_row(LP:Expr + a + LP:lte + 6);
        lp.add_row(LP:Expr + b + LP:lte + 6);
        lp.add_row(LP:Expr + c + LP:lte + 6);
        lp.add_row(LP:Expr + (LP:Expr = a)*(-5*k) + (LP:Expr = b)*(3*k) + (LP:Expr = c)*(7*k) + LP:gte + 4*k);
        lp.add_row(LP:Expr + (LP:Expr = a)*(2*k) + (LP:Expr = b)*(1*k) + (LP:Expr = c)*(-2*k) + LP:gte - 5*k);
        lp.add_row(LP:Expr + (LP:Expr = a)*(-3*k) + (LP:Expr = b)*(4*k) + LP:gte - 1*k);
        lp.add_row(LP:Expr + (LP:Expr = a)*(6*k) + (LP:Expr = b)*(-3*k) + (LP:Expr = c)*(-4*k) + LP:gte + 11*k);
        lp.solve();
        lp.solve_integral();
        report(lp);
    }
}

void test_coins() {
    {
        println("---coins: a + 3b + 4c == 6---");
        LP lp;
        a = lp.add_var("A");
        b = lp.add_var("B");
        c = lp.add_var("C");
        lp.add_row(LP:Expr + a + (LP:Expr = b)*3 + (LP:Expr = c)*4 + LP:eq + 6);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "a", a);
        report_var(lp, "b", b);
        report_var(lp, "c", c);
    }
    {
        println("---coins: a + 5b + 10c + 25d == 67---");
        LP lp;
        a = lp.add_var("A");
        b = lp.add_var("B");
        c = lp.add_var("C");
        d = lp.add_var("D");
        lp.add_row(LP:Expr + a + (LP:Expr = b)*5 + (LP:Expr = c)*10 + (LP:Expr = d)*25 + LP:eq + 67);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "a", a);
        report_var(lp, "b", b);
        report_var(lp, "c", c);
        report_var(lp, "d", d);
    }
    {
        println("---coins: 6a + 10b + 15c == 29---");
        LP lp;
        a = lp.add_var("A");
        b = lp.add_var("B");
        c = lp.add_var("C");
        lp.add_row(LP:Expr + (LP:Expr = a)*6 + (LP:Expr = b)*10 + (LP:Expr = c)*15 + LP:eq + 29);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "a", a);
        report_var(lp, "b", b);
        report_var(lp, "c", c);
    }
    {
        println("---coins: 6a + 10b + 15c == 30---");
        LP lp;
        a = lp.add_var("A");
        b = lp.add_var("B");
        c = lp.add_var("C");
        lp.add_row(LP:Expr + (LP:Expr = a)*6 + (LP:Expr = b)*10 + (LP:Expr = c)*15 + LP:eq + 30);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "a", a);
        report_var(lp, "b", b);
        report_var(lp, "c", c);
    }
    {
        println("---coins: 6a + 10b + 15c == 31---");
        LP lp;
        a = lp.add_var("A");
        b = lp.add_var("B");
        c = lp.add_var("C");
        lp.add_row(LP:Expr + (LP:Expr = a)*6 + (LP:Expr = b)*10 + (LP:Expr = c)*15 + LP:eq + 31);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "a", a);
        report_var(lp, "b", b);
        report_var(lp, "c", c);
    }
    {
        println("---coins: 6a + 10b + 15c == 43---");
        LP lp;
        a = lp.add_var("A");
        b = lp.add_var("B");
        c = lp.add_var("C");
        lp.add_row(LP:Expr + (LP:Expr = a)*6 + (LP:Expr = b)*10 + (LP:Expr = c)*15 + LP:eq + 43);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "a", a);
        report_var(lp, "b", b);
        report_var(lp, "c", c);
    }
    {
        println("---coins threshold 4: 6a + 10b + 15c == 31---");
        LP lp;
        a = lp.add_var("A");
        b = lp.add_var("B");
        c = lp.add_var("C");
        lp.add_row(LP:Expr + (LP:Expr = a)*6 + (LP:Expr = b)*10 + (LP:Expr = c)*15 + LP:eq + 31);
        lp.solve();
        lp.solve_integral(4);
        report(lp);
        report_var(lp, "a", a);
        report_var(lp, "b", b);
        report_var(lp, "c", c);
    }
    {
        println("---coins threshold 3: 6a + 10b + 15c == 31---");
        LP lp;
        a = lp.add_var("A");
        b = lp.add_var("B");
        c = lp.add_var("C");
        lp.add_row(LP:Expr + (LP:Expr = a)*6 + (LP:Expr = b)*10 + (LP:Expr = c)*15 + LP:eq + 31);
        lp.solve();
        lp.solve_integral(3);
        report(lp);
        report_var(lp, "a", a);
        report_var(lp, "b", b);
        report_var(lp, "c", c);
    }
}

void test_cover() {
    {
        println("---cover: ring of 5, one of every two neighbors---");
        LP lp;
        a = lp.add_var("A");
        b = lp.add_var("B");
        c = lp.add_var("C");
        d = lp.add_var("D");
        e = lp.add_var("E");
        lp.add_row(LP:Expr + a + b + LP:gte + 1);
        lp.add_row(LP:Expr + b + c + LP:gte + 1);
        lp.add_row(LP:Expr + c + d + LP:gte + 1);
        lp.add_row(LP:Expr + d + e + LP:gte + 1);
        lp.add_row(LP:Expr + a + e + LP:gte + 1);
        lp.solve();
        lp.solve_integral();
        report(lp);
    }
    {
        println("---cover: ring of 6, one of every two neighbors---");
        LP lp;
        a = lp.add_var("A");
        b = lp.add_var("B");
        c = lp.add_var("C");
        d = lp.add_var("D");
        e = lp.add_var("E");
        f = lp.add_var("F");
        lp.add_row(LP:Expr + a + b + LP:gte + 1);
        lp.add_row(LP:Expr + b + c + LP:gte + 1);
        lp.add_row(LP:Expr + c + d + LP:gte + 1);
        lp.add_row(LP:Expr + d + e + LP:gte + 1);
        lp.add_row(LP:Expr + e + f + LP:gte + 1);
        lp.add_row(LP:Expr + a + f + LP:gte + 1);
        lp.solve();
        lp.solve_integral();
        report(lp);
    }
    {
        println("---cover: ring of 7, one of every two neighbors---");
        LP lp;
        a = lp.add_var("A");
        b = lp.add_var("B");
        c = lp.add_var("C");
        d = lp.add_var("D");
        e = lp.add_var("E");
        f = lp.add_var("F");
        g = lp.add_var("G");
        lp.add_row(LP:Expr + a + b + LP:gte + 1);
        lp.add_row(LP:Expr + b + c + LP:gte + 1);
        lp.add_row(LP:Expr + c + d + LP:gte + 1);
        lp.add_row(LP:Expr + d + e + LP:gte + 1);
        lp.add_row(LP:Expr + e + f + LP:gte + 1);
        lp.add_row(LP:Expr + f + g + LP:gte + 1);
        lp.add_row(LP:Expr + a + g + LP:gte + 1);
        lp.solve();
        lp.solve_integral();
        report(lp);
    }
}

void test_state() {
    println("---state: ring of 3, one of every two neighbors---");
    LP lp;
    x = lp.add_var("X");
    y = lp.add_var("Y");
    w = lp.add_var("W");
    lp.add_row(LP:Expr + x + y + LP:gte + 1);
    lp.add_row(LP:Expr + y + w + LP:gte + 1);
    lp.add_row(LP:Expr + w + x + LP:gte + 1);
    println(String + "new: " + lp.get_state_string());
    lp.solve_integral();
    println(String + "integral before solve: " + lp.get_state_string());
    lp.solve();
    println(String + "solve: " + lp.get_state_string() + " z: " + lp.get_minimum()
        + " x: " + lp.get_value(x));
    lp.solve_integral();
    println(String + "integral: " + lp.get_state_string() + " z: " + lp.get_minimum());
    lp.reset();
    println(String + "reset: " + lp.get_state_string());
    x = lp.add_var("X");
    lp.add_row(LP:Expr + x + LP:lte + 2);
    lp.add_row(LP:Expr + x + LP:gte + 5);
    lp.solve();
    println(String + "infeasible: " + lp.get_state_string());
}

void test_accessors() {
    println("---accessors: x == 3, y >= 2---");
    LP lp;
    x = lp.add_var("X");
    y = lp.add_var("Y");
    lp.add_row(LP:Expr + x + LP:eq + 3);
    lp.add_row(LP:Expr + y + LP:gte + 2);
    lp.solve();
    lp.solve_integral();
    println(String + "names: " + lp.get_name(x)^ + " " + lp.get_name(y)^);
    (xlo, xhi) = lp.get_bounds(x);
    (ylo, yhi) = lp.get_bounds(y);
    println(String + "x: " + xlo + ".." + xhi + " y: " + ylo + ".." + yhi);
    LP:Var none(99);
    println(String + "no such variable: " + lp.get_value(none) + " "
        + (lp.get_name(none) == nullptr));
}

void test_cost_var() {
    {
        println("---cost var low: cost >= 4, x >= 2---");
        LP lp;
        x = lp.add_var("X");
        cost = lp.get_cost_var();
        lp.add_row(LP:Expr + cost + LP:gte + 4);
        lp.add_row(LP:Expr + x + LP:gte + 2);
        lp.solve();
        lp.solve_integral();
        report(lp);
    }
    {
        println("---cost var high: cost <= 3, x + y >= 4---");
        LP lp;
        x = lp.add_var("X");
        y = lp.add_var("Y");
        cost = lp.get_cost_var();
        lp.add_row(LP:Expr + cost + LP:lte + 3);
        lp.add_row(LP:Expr + x + y + LP:gte + 4);
        lp.solve();
        lp.solve_integral();
        report(lp);
    }
}

void test_expr() {
    {
        println("---expr repeated: x + x + x >= 7---");
        LP lp;
        x = lp.add_var("X");
        lp.add_row(LP:Expr + x + x + x + LP:gte + 7);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "x", x);
    }
    {
        println("---expr subtract: 2x - (x - y) >= 4, y <= 1---");
        LP lp;
        x = lp.add_var("X");
        y = lp.add_var("Y");
        LP:Expr row;
        row += (LP:Expr = x)*2;
        row -= LP:Expr + x - y;
        row += LP:gte;
        row += 4;
        lp.add_row(row);
        lp.add_row(LP:Expr + y + LP:lte + 1);
        lp.solve();
        lp.solve_integral();
        report(lp);
        sum = lp.get_value(x) + lp.get_value(y);
        println(String + " x + y = " + sum);
    }
    {
        println("---expr leading minus: -2x + 9 >= 3, x + y >= 5, y not costly, y <= 4---");
        LP lp;
        x = lp.add_var("X");
        y = lp.add_var("Y", false);
        lp.add_row(LP:Expr - (LP:Expr = x)*2 + 9 + LP:gte + 3);
        lp.add_row(LP:Expr + x + y + LP:gte + 5);
        lp.add_row(LP:Expr - y + LP:gte - 4);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "x", x);
        report_var(lp, "y", y);
    }
    {
        println("---expr leading minus infeasible: -x >= -3, x >= 4---");
        LP lp;
        x = lp.add_var("X");
        lp.add_row(LP:Expr - x + LP:gte - 3);
        lp.add_row(LP:Expr + x + LP:gte + 4);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "x", x);
    }
    {
        println("---expr divide: x/2 >= 3---");
        LP lp;
        x = lp.add_var("X");
        lp.add_row((LP:Expr = x)/2 + LP:gte + 3);
        lp.solve();
        lp.solve_integral();
        report(lp);
        report_var(lp, "x", x);
    }
}

/* small random programs checked against trying every point. */
void test_sweep(
    int scale
) {
    const int kCases = 500;
    int64 seed = 12345;
    matched = 0;
    solved = 0;
    for (n : 0..kCases) {
        /* rows are r[0]*a + r[1]*b + r[2]*c >= r[3]. */
        int r[16];
        for (i : 0..16) {
            seed = (seed * 16807) % 2147483647;
            pick int = seed / 65536;
            if (i % 4 == 3) {
                r[i] = pick % 25 - 6;
            } else {
                r[i] = pick % 15 - 7;
            }
        }
        LP lp;
        va = lp.add_var("A");
        vb = lp.add_var("B");
        vc = lp.add_var("C", false);
        lp.add_row(LP:Expr + va + LP:lte + 6);
        lp.add_row(LP:Expr + vb + LP:lte + 6);
        lp.add_row(LP:Expr + vc + LP:lte + 6);
        for (i : 0..4) {
            lp.add_row((LP:Expr = va)*(r[i*4]*scale) + (LP:Expr = vb)*(r[i*4+1]*scale)
                + (LP:Expr = vc)*(r[i*4+2]*scale) + LP:gte + r[i*4+3]*scale);
        }
        lp.solve();
        lp.solve_integral();
        z = lp.get_minimum();
        got_a = lp.get_value(va);
        got_b = lp.get_value(vb);
        got_c = lp.get_value(vc);

        /* try every point. the solver's own point must be one that fits. */
        best = -1;
        found = false;
        for (a : 0..7) {
            for (b : 0..7) {
                for (c : 0..7) {
                    fits = true;
                    for (i : 0..4) {
                        if (r[i*4]*a + r[i*4+1]*b + r[i*4+2]*c < r[i*4+3]) {
                            fits = false;
                            break;
                        }
                    }
                    if (fits == false) {
                        continue;
                    }
                    if (best < 0 || a + b < best) {
                        best = a + b;
                    }
                    if (a == got_a && b == got_b && c == got_c && a + b == z) {
                        found = true;
                    }
                }
            }
        }
        state = lp.get_state();
        ok = false;
        if (best < 0) {
            ok = (state == LP:State:kInfeasible);
        } else {
            ++solved;
            ok = (state == LP:State:kSolvedIntegral && z == best && found);
        }
        if (ok) {
            ++matched;
        } else {
            println(String + "case " + n + ": " + lp.get_state_string() + " z: " + z + " best: " + best);
        }
    }
    println(String + "---sweep scale " + scale + ": " + matched + " of " + kCases
        + " match, " + solved + " feasible---");
}

int32 main() {
    test_integral();
    test_strict();
    test_both_sides();
    test_one_branch();
    test_parity();
    test_two_fractions();
    test_infeasible();
    test_unused();
    test_vote();
    test_free();
    test_parity_fixed();
    test_no_cost();
    test_free_integral();
    test_threshold();
    test_reset();
    test_equals();
    test_bounds();
    test_branches();
    test_coins();
    test_cover();
    test_state();
    test_accessors();
    test_cost_var();
    test_expr();
    test_sweep(1);
    test_sweep(997);
    return 0;
}
