/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
linear programming solver.

example usage:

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
    row0 = LP:Expr + a - ab + ba + xa + LP:gte + w;
    row1 = LP:Expr + a - ab + ba + xa + LP:gte + x - xa - xb;
    /* b beats w and x. */
    row2 = LP:Expr + b + ab - ba + xb + LP:gte + w;
    row3 = LP:Expr + b + ab - ba + xb + LP:gte + x - xa - xb;
    /* limit x to a,b votes. */
    row4 = LP:Expr + xa + xb + LP:lte + xaw;
    /* limit a to b votes. */
    row5 = LP:Expr + ab + LP:lte + a;
    /* limit b to a votes. */
    row6 = LP:Expr + ba + LP:lte + baw;
    /* =tsc= to do: break ties. */
    /* add the rows. */
    lp.add_row(row0);
    lp.add_row(row1);
    lp.add_row(row2);
    lp.add_row(row3);
    lp.add_row(row4);
    lp.add_row(row5);
    lp.add_row(row6);
    println("initial matrix:");
    lp.print();
    lp.solve();
    println("solved matrix:");
    lp.print();
    lp.solve_integral();
    println("solved for integral matrix:");
    lp.print();

    z = lp.get_minimum();
    xa_val = lp.get_value(xa);
    xb_val = lp.get_value(xb);
    ab_val = lp.get_value(ab);
    ba_val = lp.get_value(ba);
    println(String + "z = " + z);
    println(String + "xa = " + xa_val);
    println(String + "xb = " + xb_val);
    println(String + "ab = " + ab_val);
    println(String + "ba = " + ba_val);

optimization:
currently:
Z: X1 + X2 + X3 >= 0
we can spend a lot of time pivoting on the X's without changing Z.
which can be terribly inefficient.
so the idea is to introduce S.
Z = S >= 0
S = X1 + X2 + X3 >= 0
conceptually correct.
implemtationally wrong.
Z = S >= 0
R1 = S - X1 - X2 - X3 >= 0

todo:
integerize user rows before adding them.
maybe integerize all rows instead of just gomory cuts.

solve_fractional():
pick the most negative row.
if none then success - check if solution is integral.
pick a column with a positive coefficient.
if none then failure.
pivot the row and column.
repeat.

solve_integral(threshold=-1):
try solving with gomory cuts.
if no solution then failure.
if integral solution and Z>=threshold then failure.
if integral solution and Z<threshold then success.
try solving with branches.
if no solution then failure.
if integral solution and Z>=threshold then failure.
if integral solution and Z<threshold then success.
now what?
we have a fractional solution.
it contains gomory cuts that we need to remove.
it contains branch constraints we want to keep.
it looks like we want to keep upper and lower integer bounds for all user variables.

solve_cuts(threshold):
insert a cut.
solve.
if no solution then failure.
if integral solution and Z>=threshold then failure.
if integral solution and Z<threshold then success.
maybe repeat.

solve_branches(threshold):
pick a user variable to constrain.
copy lp twice.
add the floor and ceil constraints.
solve fractional both.
solve integral both.
if both fail then fail.
if both are integral return the better.
if one is integral return it.
now what?
both are fractional.
return the worst? fail?

failure means set flag and return.
when there's an integral solution
    strip non-user rows.
    zero coefficients.
    set flags and return.

depth needs to be limited.
depth 6500 or so exceeds the stack and crashes.
which is kinda impressive really.
we can reach that value with normal sized problems.
one of the problems shows up with borda.
we have a set of numbers that you can increase one by +1.
and the others will absorb the change with no change to Z.
it doesn't stop until they all reach their caps.

we also hide overflow when it happens on of the branches.

known issues:
we try to preserve capacity.
but branching loses it.
we could copy self to lp_ceil.
then use self instead of floor.
avoids the floor copy.
alternatively, the move/copy operators could preserve capacity.
and copy small capacity vectors into a larger capacity vector.
instead of blowing away the capacity.
*/

import+ slids.algorithm;
import slids.dump;
import slids.linpro;
import slids.math;
import slids.string;
import+ slids.vector;

slids {

LP(
    State state_,
    VarList vars_,
    nrows_ = 0,
    Rows rows_,
    int depth_,
    bool unique_columns_ = false
) {
    _() {
        init();
    }
    ~() {
    }

    /* variable's idx name value. */
    VarInfo(
        int idx_,
        bool user_,
        bool is_costly_,
        String name_,
        /*
        we want bounds lo and hi.
        but when we find a new lo for x
        we are going to replace x with x'=x-lo.
        so the bounds of x' are 0 and hi-lo.
        so we're going to keep lo and cap.
        the bounds for x in the equations is 0..cap.
        but the bounds for x returned to the author is lo..cap+lo.
        */
        int lo_,
        int cap_ = -1
    ) {
    }
    alias VarList = Vector<VarInfo>;

    /* every column is owned by a variable. */
    Column(
        int owner_
    ) {
    }
    alias Columns = Vector<Column>;

    /*
    coefficients are rational numbers.
    0/0 indicates overflow.
    */
    Rational(
        int numer_ = 0,
        int denom_ = 1
    ) {
        int ivalue() {
            if (denom_ == 0) {
                return -1;
            }
            /* round up. */
            x = (numer_ + denom_ -1) / denom_;
            return x;
        }
        float64 fvalue() {
            if (denom_ == 0) {
                return -1.0;
            }
            n float64 = numer_;
            d float64 = denom_;
            return n / d;
        }
        op=(int rhs) {
            numer_ = rhs;
            denom_ = 1;
        }
        op+=(int rhs) {
            self += Rational(rhs);
        }
        op-=(int rhs) {
            self += - rhs;
        }
        op+=(Rational^ rhs) {
            n int64 = numer_;
            d int64 = denom_;
            n = n * rhs^.denom_ + d * rhs^.numer_;
            d = d * rhs^.denom_;
            reduce(n, d);
        }
        op-=(Rational^ rhs) {
            self += - rhs^;
        }
        op*=(Rational^ rhs) {
            n1 int64 = numer_;
            d1 int64 = denom_;
            n2 int64 = rhs^.numer_;
            d2 int64 = rhs^.denom_;
            gcd = find_gcd(n1, d2);
            n1 /= gcd;
            d2 /= gcd;
            gcd = find_gcd(n2, d1);
            n2 /= gcd;
            d1 /= gcd;
            n1 *= n2;
            d1 *= d2;
            reduce(n1, d1);
        }
        op/=(Rational^ rhs) {
            self *= rhs^.reciprocal();
        }
        op-(Rational^ rhs) {
            numer_ = - rhs^.numer_;
            denom_ = rhs^.denom_;
        }
        bool op<(Rational^ rhs) {
            int64 n1d2 = numer_;
            int64 n2d1 = denom_;
            n1d2 *= rhs^.denom_;
            n2d1 *= rhs^.numer_;
            return (n1d2 < n2d1);
        }
        bool op>(Rational^ rhs) {
            int64 n1d2 = numer_;
            int64 n2d1 = denom_;
            n1d2 *= rhs^.denom_;
            n2d1 *= rhs^.numer_;
            return (n1d2 > n2d1);
        }
        bool op==(Rational^ rhs) {
            return (numer_ == rhs^.numer_ && denom_ == rhs^.denom_);
        }
        bool op!=(Rational^ rhs) {
            return !(self == rhs^);
        }
        bool op<=(Rational^ rhs) {
            return (self < rhs^ || self == rhs^);
        }
        bool op>=(Rational^ rhs) {
            return (self > rhs^ || self == rhs^);
        }
        Rational reciprocal() {
            Rational x;
            if (numer_ == 0 || denom_ == 0) {
                x.numer_ = 0;
                x.denom_ = 0;
            } else if (numer_ > 0) {
                x.numer_ = denom_;
                x.denom_ = numer_;
            } else {
                x.numer_ = - denom_;
                x.denom_ = - numer_;
            }
            return x;
        }
        Rational fractional_part() {
            Rational x;
            if (denom_ == 0) {
                x.numer_ = 0;
                x.denom_ = 0;
                return x;
            }
            n = numer_ % denom_;
            if (n < 0) {
                n += denom_;
            }
            x.numer_ = n;
            x.denom_ = denom_;
            return x;
        }
        int floor() {
            k = self - fractional_part();
            return k.numer_;
        }
        int ceil() {
            if (denom_ == 1) {
                return numer_;
            }
            k = self + 1;
            return k.floor();
        }
        void reduce(int64 n, int64 d) {
            /* arbitrarily chosen maximum to try to prevent overflow. */
            const kMax int64 = 1 << 30;

            if (d == 0) {
                numer_ = 0;
                denom_ = 0;
                return;
            }
            if (n == 0) {
                numer_ = 0;
                denom_ = 1;
                return;
            }

            /* save the sign. */
            s = n;
            if (n < 0) {
                n = - n;
            }

            if (d > 1) {
                a = find_gcd(n, d);
                n /= a;
                d /= a;
            }

            if (n > kMax || d > kMax) {
                numer_ = 0;
                denom_ = 0;
                return;
            }

            /* restore the sign. */
            if (s < 0) {
                n = - n;
            }

            numer_ int = n;
            denom_ int = d;
        }
    }

    /* a term is a variable index and its coefficient. */
    Term(
        int var_idx_,
        Rational coeff_
    ) { }
    alias Terms = Vector<Term>;

    /*
    every row is owned by a variable, has a constant,
    and a list of terms.
    */
    Row(
        int owner_,
        Rational constant_,
        Terms terms_,
        bool is_equals_
    ) {
    }
    alias Rows = Vector<Row>;

    /* inequality relation classes and enum. */
    Comparison : lt() {
        _() {
            relation_ = kLT;
        }
        ~() {
        }
    }
    Comparison : gt() {
        _() {
            relation_ = kGT;
        }
        ~() {
        }
    }
    Comparison : lte() {
        _() {
            relation_ = kLTE;
        }
        ~() {
        }
    }
    Comparison : gte() {
        _() {
            relation_ = kGTE;
        }
        ~() {
        }
    }
    Comparison : eq() {
        _() {
            relation_ = kEQ;
        }
        ~() {
        }
    }

    /* an expression is how we build a row. */
    Expr(
        Rational constant_,
        Relation relation_ = kErr,
        Terms terms_
    ) {
        _() { }
        ~() { }

        void reset() {
            constant_ = 0;
            relation_ = kErr;
            terms_.clear();
        }

        op=(int rhs) {
            reset();
            self += rhs;
        }
        op+=(int rhs) {
            if (relation_ == kErr) {
                constant_ += rhs;
            } else {
                constant_ -= rhs;
            }
        }
        op-=(int rhs) {
            self += - rhs;
        }
        op+=(Rational^ rhs) {
            if (relation_ == kErr) {
                constant_ += rhs^;
            } else {
                constant_ -= rhs^;
            }
        }
        op-=(Rational^ rhs) {
            self += - rhs^;
        }
        op=(Var^ rhs) {
            reset();
            self += rhs;
        }
        op+=(Var^ rhs) {
            term = terms_.append();
            term^.var_idx_ = rhs^.idx_;
            term^.coeff_ = 1;
            if (relation_ != kErr) {
                term^.coeff_ = -1;
            }
        }
        op-=(Var^ rhs) {
            term = terms_.append();
            term^.var_idx_ = rhs^.idx_;
            term^.coeff_ = -1;
            if (relation_ != kErr) {
                term^.coeff_ = 1;
            }
        }
        op+=(Comparison^ rhs) {
            if (relation_ != kErr) {
                println("**Error** expression has multiple comparison operations.");
            }
            relation_ = rhs^.relation_;
        }
        op+=(Expr^ rhs) {
            /*
            we need to add/subtract the rhs to/from the lhs.
            depending on which one has seen the comparison relation.

            lhs\rhs | yes   | no
            --------+-------+---------
            yes     | error | subtract
            no      | add   | add

            in other words, if the lhs has the comparison relation,
            then we subtract the rhs.
            otherwise, we add the rhs.
            */
            relation = relation_;
            nrelations = 0;
            if (relation_ != kErr) {
                ++nrelations;
            }
            if (rhs^.relation_ != kErr) {
                ++nrelations;
                relation_ = rhs^.relation_;
            }
            if (nrelations > 1) {
                println("**Error** expression has multiple comparison operations.");
            }
            if (relation == kErr) {
                constant_ += rhs^.constant_;
            } else {
                constant_ -= rhs^.constant_;
            }
            sz = terms_.size() + rhs^.terms_.size();
            terms_.reserve(sz);
            for (rhs_term : rhs^.terms_) {
                lhs_term = terms_.append();
                lhs_term^.var_idx_ = rhs_term^.var_idx_;
                if (relation == kErr) {
                    lhs_term^.coeff_ = rhs_term^.coeff_;
                } else {
                    lhs_term^.coeff_ = - rhs_term^.coeff_;
                }
            }
        }
        op-=(Expr^ rhs) {
            self += rhs^ * -1;
        }
        op*=(int rhs) {
            if (relation_ != kErr) {
                println("**Error** expression multiplication term contains a comparison.");
            }
            if (constant_.numer_ != 0) {
                println("**Error** expression multiplication term contains a non-zero constant.");
            }
            for (term : terms_) {
                term^.coeff_ *= rhs;
            }
        }
        op/=(int rhs) {
            if (relation_ != kErr) {
                println("**Error** expression division term contains a comparison.");
            }
            if (constant_.numer_ != 0) {
                println("**Error** expression division term contains a non-zero constant.");
            }
            for (term : terms_) {
                term^.coeff_ /= rhs;
            }
        }
        op*=(Rational^ rhs) {
            if (relation_ != kErr) {
                println("**Error** expression multiplication term contains a comparison.");
            }
            if (constant_.numer_ != 0) {
                println("**Error** expression multiplication term contains a non-zero constant.");
            }
            for (term : terms_) {
                term^.coeff_ *= rhs^;
            }
        }
        op/=(Rational^ rhs) {
            if (relation_ != kErr) {
                println("**Error** expression division term contains a comparison.");
            }
            if (constant_.numer_ != 0) {
                println("**Error** expression division term contains a non-zero constant.");
            }
            for (term : terms_) {
                term^.coeff_ /= rhs^;
            }
        }
    }

    /* safe to copy. safe to move. */
    op<--(mutable LP^ rhs) {
        if (^self == rhs) {
            return;
        }

        /* steal resources from rhs. */
        verbose_ = rhs^.verbose_;
        debug_ = rhs^.debug_;
        state_ = rhs^.state_;
        vars_ <-- rhs^.vars_;
        nrows_ = rhs^.nrows_;
        rows_ <-- rhs^.rows_;
        depth_ = rhs^.depth_;
        unique_columns_ = rhs^.unique_columns_;

        /* leave rhs in a valid but not usable state. */
        rhs^.state_ = kUnsolved;
        rhs^.nrows_ = 0;
        rhs^.depth_ = 0;
        rhs^.unique_columns_ = false;
    }

    /* reset everything. */
    void reset() {
        state_ = kUnsolved;
        vars_.clear();
        reset_rows();
        depth_ = 0;
        unique_columns_ = false;
        init();
    }

    /*
    reset rows without freeing memory.
    */
    void reset_rows() {
        for (rix : 0..nrows_) {
            row = ^rows_[rix];
            row^.owner_ = -1;
            row^.constant_ = 0;
            row^.terms_.clear();
            row^.is_equals_ = false;
        }
        nrows_ = 0;
    }

    /* private api used by ctor and reset. */
    void init() {
        /* add the column for constants. */
        z = add_var("Z", false, false);

        /* add an empty Z row. */
        row = Expr + 0 + gte + 0;
        add_row(z, row);
        /*
        Z: 0 >= 0
        */

        /* add the S variable. */
        s = add_var("S", true, true);
        /*
               S
        Z: 0 + 1 >= 0
        */

        /* add the mostly empty S row. */
        row = Expr + s + gte + 0;
        add_row(row);
        /*
                S
        Z:  0 + 1 >= 0
        R1: 0 + 1 >= 0
        */

        /*
        in the future when we add costly user variables.
                S   A   B   C
        Z:  0 + 1             >= 0
        R1: 0 + 1 - 1 - 1 - 1 >= 0
        */
    }

    /* print the matrix. */
    void print() {
        String s;

        /* find the width of the row index numbers. */
        idx_width = 0;
        for (i : 0..nrows_) {
            s = i;
            len int = s.size();
            idx_width = math:max(idx_width, len);
        }
        Format xfmt;
        xfmt.min_width_ = idx_width;

        /* find the width of the variable names. */
        name_width = 0;
        for (var : vars_) {
            s = String + var^.name_;
            len int = s.size();
            name_width = math:max(name_width, len);
        }
        Format nfmt;
        nfmt.min_width_ = name_width;

        /* find the needed precision. */
        precision = 0;
        for (rix : 0..nrows_) {
            row = ^rows_[rix];
            int get_precision(int denom) {
                switch (denom) {
                    /* integer */
                    1: { return 0; }
                    /* these need only a single digit. */
                    2: 5: 10: { return 1; }
                    /* everything else is truncated to 2 digits. */
                    default: { return 2; }
                }
            }
            prec = get_precision(row^.constant_.denom_);
            precision = math:max(precision, prec);
            if (precision >= 2) {
                break precision_loop;
            }
            for (term : row^.terms_) {
                prec = get_precision(term^.coeff_.denom_);
                precision = math:max(precision, prec);
                if (precision >= 2) {
                    break precision_loop;
                }
            }
        } :precision_loop;
        Format cfmt;
        cfmt.float_style_ = kFixedPoint;
        cfmt.precision_ = precision;

        /* find the width of the constants and coefficients. */
        coeff_width = name_width;
        for (rix : 0..nrows_) {
            row = ^rows_[rix];
            int get_string_length(Rational^ x) {
                konst = x^.fvalue();
                ss = cfmt*konst;
                slen int = ss.size();
                return slen;
            }
            /* constants are signed. */
            len = get_string_length(row^.constant_);
            coeff_width = math:max(coeff_width, len);
            for (term : row^.terms_) {
                /* exclude the coefficient sign. */
                x = term^.coeff_;
                x.numer_ = math:abs(x.numer_);
                len = get_string_length(x);
                coeff_width = math:max(coeff_width, len);
            }
        }
        cfmt.justify_ = kRightJustify;
        cfmt.min_width_ = coeff_width;

        /* ensure the column formats are the same width. */
        nfmt.min_width_ = coeff_width;

        /* print the column headers. */
        s.clear();
        s = xfmt*"" + "  " + nfmt*"" + "   " + cfmt*"";
        for (term : rows_[0].terms_) {
            idx = term^.var_idx_;
            name = ^vars_[idx].name_;
            s = s + "   " + cfmt*name^;
        }
        println(s);

        /* print the rows. */
        for (i : 0..nrows_) {
            row = ^rows_[i];
            owner = row^.owner_;
            konst = row^.constant_.fvalue();
            name = ^vars_[owner].name_;
            separator = ':';
            if (row^.is_equals_) {
                separator = '=';
            }
            s = String + xfmt*i + separator + " " + nfmt*name^ + " = " + cfmt*konst;
            for (term : row^.terms_) {
                if (term^.coeff_.numer_) {
                    coeff = term^.coeff_.fvalue();
                    sign = "+";
                    if (coeff < 0.0) {
                        coeff = - coeff;
                        sign = "-";
                    }
                    s = s + " " + sign + " " + cfmt*coeff;
                } else {
                    s = s + "   " + cfmt*"";
                }
            }
            println(s);
        }

        /* print the variables and bounds. */
        min_width = nfmt.min_width_;
        if (min_width < 3) {
            min_width = 3;
        }
        Format vfmt;
        vfmt.justify_ = kRightJustify;
        vfmt.min_width_ = min_width;
        s = "   ";
        for (var : vars_) {
            s += " ";
            s += vfmt*var^.name_;
        }
        println(s);
        s = "hi:";
        for (var : vars_) {
            s += " ";
            hi = var^.cap_;
            if (hi < 0) {
                s += vfmt*"inf";
            } else {
                hi += var^.lo_;
                s += vfmt*hi;
            }
        }
        println(s);
        s = "lo:";
        for (var : vars_) {
            lo = var^.lo_;
            s += " ";
            if (lo < 0) {
                s += vfmt*"inf";
            } else {
                s += vfmt*lo;
            }
        }
        println(s);
    }

    /* return the state. */
    State const get_state() {
        return state_;
    }

    /* return the state as a string. */
    String const get_state_string() {
        (const char)[] s = "error";
        switch (state_) {
            kUnsolved: { s = "unsolved"; }
            kSolvedFractional: { s = "solved fractional"; }
            kSolvedIntegral: { s = "solved integral"; }
            kInfeasible: { s = "infeasible"; }
            kOverflow: { s = "overflow"; }
        }
        return s;
    }

    /* return true if the state is solved fractional or integral. */
    bool const is_solved() {
        if (state_ == kSolvedFractional) {
            return true;
        }
        if (state_ == kSolvedIntegral) {
            return true;
        }
        return false;
    }

    /* add a user variable. */
    Var add_var(
        String^ name,
        bool is_costly
    ) {
        return add_var(name, true, is_costly);
    }

    /* add a user variable. */
    Var add_var(
        String^ name,
        bool user,
        bool is_costly
    ) {
        state_ = kUnsolved;

        idx int = vars_.size();
        vi = vars_.append();
        vi^.idx_ = idx;
        vi^.user_ = user;
        vi^.is_costly_ = is_costly;
        vi^.name_ = name^;
        vi^.lo_ = 0;
        vi^.cap_ = -1;

        if (user == false) {
            return Var(idx);
        }

        /*
        user vars must be lowest index.
        before solve, all user vars are columns.
        all non-user vars are rows.
        */
        for (var : vars_) {
            /* skip Z,S. */
            if (var^.idx_ <= 1) {
                continue;
            }
            /* skip user vars. */
            if (var^.user_) {
                continue;
            }

            /* swap the fields except the idx. */
            var^ <--> vi^;
            var^.idx_ <--> vi^.idx_;
            idx = var^.idx_;
            other_idx = vi^.idx_;

            /* find and update the row. */
            for (rix : 0..nrows_) {
                row = ^rows_[rix];
                if (row^.owner_ == idx) {
                    row^.owner_ = other_idx;
                    break;
                }
            }
            break;
        }

        /* security check. */
        if (nrows_ > 2) {
            println("**Error** add variables before adding rows.");
        }

        /* add the user var to the Z row. */
        term = rows_[0].terms_.append();
        term^.var_idx_ = idx;
        if (nrows_ == 1) {
            term^.coeff_ = 1;
        } else {
            term^.coeff_ = 0;
        }

        /* subtract the user var from the S row. */
        if (nrows_ > 1) {
            term = rows_[1].terms_.append();
            term^.var_idx_ = idx;
            if (is_costly) {
                term^.coeff_ = -1;
            } else {
                term^.coeff_ = 0;
            }
        }

        return Var(idx);
    }

    /* add a user row. */
    void add_row(
        Expr^ expr
    ) {
        nvars int = vars_.size();
        name = String + "R" + nvars;
        row_var = add_var(name, false, false);
        add_row(row_var, expr);
    }

    /* add a row. */
    void add_row(
        Var^ var,
        Expr^ expr
    ) {
        state_ = kUnsolved;

        nuser_vars = 0;
        if (nrows_ > 0) {
            nuser_vars int = rows_[0].terms_.size();
        }

        Row^ row = append_row();
        row^.owner_ = var^.idx_;
        row^.constant_ = expr^.constant_;
        row^.terms_.resize(nuser_vars);
        row^.is_equals_ = false;

        /* init the terms. */
        for (i : 0..nuser_vars) {
            term = ^row^.terms_[i];
            term^.var_idx_ = rows_[0].terms_[i].var_idx_;
            term^.coeff_ = 0;
        }

        /* copy the terms from the expr to the row. */
        for (var_term : expr^.terms_) {
            found = false;
            var_idx = var_term^.var_idx_;
            for (row_term : row^.terms_) {
                if (row_term^.var_idx_ == var_idx) {
                    row_term^.coeff_ += var_term^.coeff_;
                    found = true;
                    break;
                }
            }
            if (found == false) {
                println(String + "Error: Column not found for " + vars_[var_idx].name_
                    + " (" + var_idx + ").");
            }
        }

        /* convert less-than rows. */
        rel = expr^.relation_;
        if (rel == kErr) {
            println("Error: added row has no relation.");
            rel = kGTE;
        }
        /* special handling for equals rows. */
        if (rel == kEQ) {
            row^.is_equals_ = true;
            rel = kGTE;
        }
        if (rel == kLT || rel == kLTE) {
            row^.constant_ = - row^.constant_;
            for (row_term : row^.terms_) {
                row_term^.coeff_ = - row_term^.coeff_;
            }
            if (rel == kLT) {
                rel = kGT;
            } else {
                rel = kGTE;
            }
        }

        /* convert greater-than rows. */
        if (rel == kGT) {
            row^.constant_ -= 1;
        }
    }

    /*
    re-use an existing row before creating a new one.
    */
    Row^ append_row() {
        cap int = rows_.size();
        old_nrows = nrows_++;
        if (cap <= old_nrows) {
            return rows_.append();
        }
        return ^rows_[old_nrows];
    }

    /*
    remove a row without removing the row.
    */
    void remove_row(
        int row_idx
    ) {
        /* save and clear the terms from the removed row. */
        Terms terms <-- rows_[row_idx].terms_;
        terms.clear();

        /* update count. */
        --nrows_;

        /* shuffle everything forward. */
        for (rix : row_idx..nrows_) {
            rows_[rix] <-- rows_[rix+1];
        }

        /* reset the last row with the saved terms. */
        row = ^rows_[nrows_];
        row^.owner_ = -1;
        row^.constant_ = 0;
        row^.terms_ <-- terms;
        row^.is_equals_ = false;
    }

    /* adjust the bounds for the variable. */
    bool adjust_var_bounds(
        int var_idx,
        int new_lo,
        int new_cap
    ) {
        var = ^vars_[var_idx];
        return adjust_var_bounds(var, new_lo, new_cap);
    }

    /* adjust the bounds for the variable. */
    bool adjust_var_bounds(
        mutable VarInfo^ var,
        int new_lo,
        int new_cap
    ) {
        if (verbose_) {
            dump(#var^.name_);
            dump(#var^.lo_);
            dump(#var^.cap_);
            dump(#new_lo);
            dump(#new_cap);
        }
        /* the variable is infeasible. */
        if (var^.lo_ < 0 && var^.cap_ < 0) {
            return false;
        }
        /* check if setting to infeasible. */
        if (new_lo < 0 && new_cap < 0) {
            var^.lo_ = -1;
            var^.cap_ = -1;
            state_ = kInfeasible;
            return true;
        }
        /* set the new lo. */
        changed = false;
        if (new_lo > 0) {
            /*
            internally X is 0..cap.
            externally X is lo..(lo+cap).
            so when internal lo changes.
            so the external lo goes up.
            and the cap goes down.
            */
            var^.lo_ += new_lo;
            if (var^.cap_ >= 0) {
                /* check infeasible. */
                if (var^.cap_ < new_lo) {
                    var^.lo_ = -1;
                    var^.cap_ = -1;
                    state_ = kInfeasible;
                    return true;
                }
                var^.cap_ -= new_lo;
            }
            changed = true;
        }
        /* set the new cap. */
        if (new_cap >= 0) {
            /* set or shrink the cap. */
            old_cap = var^.cap_;
            if (old_cap < 0 || old_cap > new_cap) {
                var^.cap_ = new_cap;
                changed = true;
            }
        }
        return changed;
    }

    /* return the cost variable. */
    Var get_cost_var() {
        /* the S variable is always index 1. */
        return Var(1);
    }

    /* remove duplicate columns. */
    void remove_duplicate_columns() {
        if (unique_columns_) {
            return;
        }
        unique_columns_ = true;

        /* find and mark duplicate columnns. */
        ncols int = rows_[0].terms_.size();
        for (i : 0..(ncols-1)) {
            for (k : (i+1)..ncols) {
                col_var = rows_[0].terms_[i].var_idx_;
                if (col_var < 0) {
                    continue next_k;
                }
                for (rix : 0..nrows_) {
                    row = ^rows_[rix];
                    if (row^.terms_[i].coeff_ != row^.terms_[k].coeff_) {
                        continue next_k;
                    }
                }
                col_var = rows_[0].terms_[k].var_idx_;
                adjust_var_bounds(col_var, 0, 0);
                rows_[0].terms_[k].var_idx_ = -1;
            } : next_k;
        } : next_i;

        /* move columns from the back to the front. */
        src_col = ncols - 1;
        dst_col = 0;
        while (dst_col <= src_col) {
            src_var = rows_[0].terms_[src_col].var_idx_;
            if (src_var < 0) {
                --src_col;
                continue;
            }
            dst_var = rows_[0].terms_[dst_col].var_idx_;
            if (dst_var >= 0) {
                ++dst_col;
                continue;
            }

            if (dst_col != src_col) {
                for (rix : 0..nrows_) {
                    row = ^rows_[rix];
                    src_term = ^row^.terms_[src_col];
                    row^.terms_[dst_col] = src_term^;
                    src_term^.var_idx_ = -1;
                    src_term^.coeff_ = 0;
                }
            }
            ++dst_col;
        }

        /* remove the rows. */
        for (rix : 0..nrows_) {
            row = ^rows_[rix];
            row^.terms_.resize(dst_col);
        }
    }

    /* find a solution. */
    void solve(
        int threshold
    ) {
        /* remove duplicate columns. */
        remove_duplicate_columns();

        /* construction may overflow. */
        check_numeric_stability();
        if (state_ != kUnsolved) {
            return;
        }

        /* grab z0 before simplify. */
        z0 = rows_[0].constant_;

        /* remove rows that do not contribute to a solution. */
        simplify();
        if (state_ != kUnsolved) {
            return;
        }

        /*
        pick the most negative row.
        if none then success - check if solution is integral.
        pick a column with a positive coefficient.
        if none then failure.
        pivot the row and column.
        repeat.
        */

        //if (verbose_) { print(); }

        for (iter = 0) () {++iter;} {
            //if (verbose_) { dump(#iter); }

            if (threshold >= 0) {
                zi = rows_[0].constant_.ivalue();
                if (zi >= threshold) {
                    state_ = kInfeasible;
                    return;
                }
            }

            /* find a pivot row with a negative constant. */
            //pivot_row_idx = find_most_negative_row();
            pivot_row_idx = find_blands_row();
            if (verbose_) { dump(#pivot_row_idx); }
            if (pivot_row_idx < 0) {
                //println("no rows have a negative constant.");
                /* success */
                state_ = kSolvedFractional;
                break;
            }
            //println(String + "row " + pivot_row_idx + " has the most negative constant " + min_konst);

            /*
            find the pivot column:
            - row coefficient is positive.
            - minimizes Z/K ratio.
            */
            pivot_col_idx = find_positive_pivot_column(pivot_row_idx);
            if (verbose_) { dump(#pivot_col_idx); }
            if (pivot_col_idx < 0) {
                //println("no positive coefficients found.");
                /* failure. */
                state_ = kInfeasible;
                return;
            }
            //println(String + "pivot is column " + pivot_col_idx + " minimum ratio " + min_ratio);

            /* solve column variable for row variable. replace the row. */
            pivot(pivot_row_idx, pivot_col_idx);
            check_numeric_stability();
            if (state_ == kOverflow) {
                return;
            }
        }

        z1 = rows_[0].constant_;
        if (z1.numer_ < 0) {
            println(String + "Error: z1 = " + z1.numer_ + "/" + z1.denom_);
            state_ = kInfeasible;
            return;
        }

        n0 int64 = z0.numer_;
        n1 int64 = z1.numer_;
        n0 *= z1.denom_;
        n1 *= z0.denom_;
        if (n1 < n0) {
            println(String + "Error: z1 = " + z1.numer_ + "/" + z1.denom_
                + " is less than z0 = " + z0.numer_ + "/" + z0.denom_);
        }

        /* check if the solution is actually integral. */
        set_solved_integral();
    }

    void solve_integral(int threshold) {
        /* must solve fractional first. */
        if (state_ == kUnsolved) {
            return;
        }

        /* solve fractional failed. */
        if (state_ == kInfeasible) {
            return;
        }

        /* check for overflow. */
        if (state_ == kOverflow) {
            return;
        }

        /* check if z hit the threshold. */
        if (threshold >= 0) {
            z = rows_[0].constant_.ivalue();
            if (z >= threshold) {
                state_ = kInfeasible;
                return;
            }
        }

        /* already solved integral. */
        if (state_ == kSolvedIntegral) {
            return;
        }

        /*
        this is a quickie hack to see if there's a minimal solution.
        add row: S >= ceil(Z)
        keep boosting S until Z is integral.
        limit number of iterations.
        */
        for (i : 0..10) {
            /* stop on integer z. */
            if (rows_[0].constant_.denom_ == 1) {
                break;
            }
            z = rows_[0].constant_.ivalue();
            if (threshold >= 0 && z >= threshold) {
                state_ = kInfeasible;
                return;
            }
            zk = rows_[0].constant_;

            pivot_S_to_column();
            s Expr = Var(1);
            vi = ^vars_[1];
            row = s + vi^.lo_ + gte + z;
            add_row(row);
            solve(threshold);

            /* done if integral or infeasible. */
            if (state_ != kSolvedFractional) {
                return;
            }

            new_z = rows_[0].constant_.ivalue();
            if (new_z <= z) {
                new_zk = rows_[0].constant_;
                if (new_zk.denom_ != 1) {
                    println(String + "Error: z=" + zk.numer_ + "/" + zk.denom_
                        + "  -->  z=" + new_zk.numer_ + "/" + new_zk.denom_);
                }
                break;
            }
        }

        /* try cuts and branches. */
        solve_cut_and_branch(threshold);
    }

    void pivot_S_to_column() {
        /* done quickly if S owns a column. */
        ncols int = rows_[0].terms_.size();
        for (i : 0..ncols) {
            term = ^rows_[0].terms_[i];
            if (term^.var_idx_ == 1) {
                return;
            }
        }

        /* find the S row. */
        row_idx = -1;
        for (i : 1..nrows_) {
            row = ^rows_[i];
            if (row^.owner_ == 1) {
                row_idx = i;
                break;
            }
        }
        if (row_idx < 0) {
            println("Error: No row is owned by S.");
            return;
        }

        /* find a column with a non-zero term. */
        ncols int = rows_[0].terms_.size();
        col_idx = -1;
        for (i : 0..ncols) {
            term = ^rows_[0].terms_[i];
            if (term^.coeff_.numer_) {
                col_idx = i;
                break;
            }
        }
        if (col_idx < 0) {
            println("Error: S row has no non-zero term.");
            return;
        }

        /* pivot S to the column. */
        pivot(row_idx, col_idx);
    }

    void solve_cut_and_branch(int threshold) {

        /* must have a fractional solution. */
        if (state_ != kSolvedFractional) {
            return;
        }

        /* check for infeasible rows. */
        check_infeasible_rows();
        if (state_ == kInfeasible) {
            return;
        }

        /* solve using gomory cuts. */
        solve_cuts(threshold);
        if (is_solved() == false) {
            return;
        }

        /* check if z hit the threshold. */
        if (threshold >= 0) {
            z = rows_[0].constant_.ivalue();
            if (z >= threshold) {
                state_ = kInfeasible;
                return;
            }
        }

        /* solution is integral. */
        if (state_ == kSolvedIntegral) {
            return;
        }

        /* check for infeasible rows again. */
        check_infeasible_rows();
        if (state_ == kInfeasible) {
            return;
        }

        /* try the two branches. */
        solve_branches(threshold);
    }

    /* fractional constant + whole coefficients is infeasible. */
    void check_infeasible_rows() {
        for (rix : 0..nrows_) {
            row = ^rows_[rix];
            /* skip Z. */
            if (row^.owner_ == 0) {
                continue;
            }
            /* skip integer constants. */
            if (row^.constant_.denom_ == 1) {
                continue;
            }
            all_whole = true;
            for (term : row^.terms_) {
                if (term^.coeff_.denom_ != 1) {
                    all_whole = false;
                    break;
                }
            }
            if (all_whole) {
                state_ = kInfeasible;
                return;
            }
        }
   }

    void solve_cuts(
        int threshold
    ) {
        /* must have a fractional solution. */
        if (state_ != kSolvedFractional) {
            return;
        }

        /* find a fractional user variable. */
        frac_row_idx = find_most_fractional_row_with_terms();
        if (frac_row_idx < 0) {
            set_solved_integral();
            return;
        }
        if (verbose_) {
            println("solve_cuts:");
            print();
            dump(#frac_row_idx);
        }

        all_small = check_all_small_coefficients();
        if (all_small == false) {
            return;
        }

        /* insert a single gomory cut and re-solve. */
        frac_row = ^rows_[frac_row_idx];
        if (verbose_) {
            dump(#vars_[frac_row^.owner_].name_);
        }
        Expr expr;
        for (term : frac_row^.terms_) {
            if (term^.coeff_.numer_ == 0) {
                continue;
            }

            coeff = - term^.coeff_;
            frac = coeff.fractional_part();
            if (frac.numer_ == 0) {
                continue;
            }
            if (verbose_) {
                dump(#frac.numer_);
                dump(#frac.denom_);
                dump(#vars_[term^.var_idx_].name_);
            }

            var = Expr + Var(term^.var_idx_);
            expr += var * frac;
        }
        if (expr.terms_.size() == 0) {
            return;
        }

        /* integer-ize the row. */
        rhs = frac_row^.constant_.fractional_part();
        if (verbose_) {
            dump(#rhs.numer_);
            dump(#rhs.denom_);
        }
        done = false;
        while (done == false) {
            done = true;
            for (term : expr.terms_) {
                d = term^.coeff_.denom_;
                if (d == 1) {
                    continue;
                }
                if (d == 0) {
                    return;
                }
                rhs *= d;
                if (rhs.denom_ == 0) {
                    return;
                }
                for (t : expr.terms_) {
                    t^.coeff_ *= d;
                    if (t^.coeff_.denom_ == 0) {
                        return;
                    }
                }
                done = false;
            }
        }
        if (verbose_) {
            dump(#rhs.numer_);
            dump(#rhs.denom_);
            for (term : expr.terms_) {
                dump(#term^.coeff_.numer_);
                dump(#term^.coeff_.denom_);
                dump(#vars_[term^.var_idx_].name_);
            }
        }

        /* find the gcd of all terms. */
        gcd = -1;
        for (term : expr.terms_) {
            n = term^.coeff_.numer_;
            if (n < 0) {
                n = - n;
            }
            if (gcd < 0) {
                gcd = n;
            } else {
                gcd int = find_gcd(gcd, n);
            }
            if (gcd == 1) {
                break;
            }
        }
        if (verbose_) {
            dump(#gcd);
        }

        /* divide out the gcd. */
        if (gcd > 1) {
            for (term : expr.terms_) {
                term^.coeff_.numer_ /= gcd;
            }

            Rational x;
            x.numer_ = 1;
            x.denom_ = gcd;
            rhs *= x;
        }

        /* round up the constant. */
        d = rhs.denom_;
        if (d > 1) {
            n = rhs.numer_;
            s = n;
            if (n < 0) {
                n = - n;
            }
            n = (n + d-1) / d;
            if (s < 0) {
                n = - n;
            }
            rhs = n;
        }

        Expr row = expr + gte + rhs;
        if (verbose_) {
            dump(#row.constant_.numer_);
            dump(#row.constant_.denom_);
            for (term : row.terms_) {
                dump(#term^.coeff_.numer_);
                dump(#term^.coeff_.denom_);
                dump(#vars_[term^.var_idx_].name_);
            }
        }
        add_row(row);
        if (verbose_) {
            print();
        }
        solve(threshold);
        if (verbose_) {
            dump(#state_);
        }
    }

    /*
    gomory cuts make coefficients explode.
    pick an arbitrary limit.
    and don't cut if any numerator or denominator is too big.
    */
    bool check_all_small_coefficients() {
        for (rix : 0..nrows_) {
            row = ^rows_[rix];
            small = check_small(row^.constant_);
            if (small == false) {
                return false;
            }
            for (term : row^.terms_) {
                small = check_small(term^.coeff_);
                if (small == false) {
                    return false;
                }
            }
        }
        return true;
    }

    bool check_small(Rational^ x) {
        const int kArbitraryLimit = 1 << 12;
        /* might as well check overflow while we're here. */
        if (x^.denom_ == 0) {
            state_ = kOverflow;
            return false;
        }
        if (x^.denom_ >= kArbitraryLimit) {
            /* no cut. bail leaving lp as was. */
            return false;
        }
        if (x^.numer_ >= kArbitraryLimit) {
            /* no cut. bail leaving lp as was. */
            return false;
        }
        if (x^.numer_ <= - kArbitraryLimit) {
            /* no cut. bail leaving lp as was. */
            return false;
        }
        return true;
    }

    /* check for numeric overflow. */
    void check_numeric_stability() {
        for (rix : 0..nrows_) {
            row = ^rows_[rix];
            if (row^.constant_.denom_ == 0) {
                state_ = kOverflow;
                return;
            }
            for (term : row^.terms_) {
                if (term^.coeff_.denom_ == 0) {
                    state_ = kOverflow;
                    return;
                }
            }
        }
    }

    void solve_branches(int threshold) {
        /* must have a fractional solution. */
        if (state_ != kSolvedFractional) {
            return;
        }

        /* locals. */
        return_ceil = false;
        return_floor = false;

        /* find the row with the most fractional user variable. */
        frac_row_idx = find_most_fractional_user_row();
        if (frac_row_idx < 0) {
            /* shouldn't really be able to get here. */
            set_solved_integral();
            return;
        }

        /* get the row variable lower bound. */
        frac_row = ^rows_[frac_row_idx];
        frac_konst = frac_row^.constant_.fvalue();
        konst_floor int = math:floor(frac_konst);
        konst_ceil int = math:ceil(frac_konst);
        row_var = ^vars_[frac_row^.owner_];
        if (verbose_) {
            dump(#threshold);
            dump(#depth_);
            dump(#vars_[frac_row^.owner_].name_);
            print();
        }
        if (debug_) {
            println(String + row_var^.name_ + "=" + frac_konst
                + " depth=" + depth_ + " Z=" + rows_[0].constant_.fvalue()
                + " lo=" + row_var^.lo_ + " cap=" + row_var^.cap_
                + " threshold=" + threshold);
        }

        /* stop when we hit the parent's best possible result. */
        stop_value = rows_[0].constant_.ivalue();
        if (verbose_) {
            dump(#stop_value);
            dump(#threshold);
        }

        /*
        copy the matrix.
        replace row var X with X - ceil.
        set its cap.
        */
        lp_ceil = self;
        row_cap = row_var^.cap_;
        if (row_cap >= 0 && konst_ceil > row_cap) {
            lp_ceil.state_ = kInfeasible;
        } else {
            ++lp_ceil.depth_;
            /* non-pivot way to set the lower bound on the row variable. */
            lp_ceil.state_ = kUnsolved;
            lp_ceil.adjust_var_bounds(frac_row^.owner_, konst_ceil, -1);
            row = ^lp_ceil.rows_[frac_row_idx];
            row^.constant_ -= konst_ceil;
            if (verbose_) {
                println("ceil branch:");
                lp_ceil.print();
            }

            /* solve it. */
            lp_ceil.solve(threshold);
            if (verbose_) {
                println("ceil solve:");
                lp_ceil.print();
            }
            if (verbose_) {
                if (lp_ceil.is_solved()) {
                    dump(#lp_ceil.depth_);
                    z = lp_ceil.rows_[0].constant_;
                    dump(#z.numer_);
                    dump(#z.denom_);
                }
            }

            /* short circuit an optimal solution. */
            if (lp_ceil.state_ == kSolvedIntegral) {
                z = lp_ceil.get_minimum();
                if (z == stop_value) {
                    self <-- lp_ceil;
                    return;
                }
                /* update the threshold. */
                if (threshold < 0 || z < threshold) {
                    /* we want to return this solution. */
                    threshold = z;
                    return_ceil = true;
                    return_floor = false;
                }
            }
        }

        /*
        add a row to a copy of the matrix.
        var <= floor
        */
        lp_floor = self;
        /* no condition but keep the formatting the same as lp_ceil. */
        {
            ++lp_floor.depth_;
            /*
            the no pivot method.
            add new row: floor >= old row
            */
            row = (Expr=konst_floor) + gte + frac_row^.constant_;
            for (term : frac_row^.terms_) {
                if (term^.coeff_.numer_ == 0) {
                    continue;
                }
                var Expr = Var(term^.var_idx_);
                row += var * term^.coeff_;
            }
            lp_floor.add_row(row);
            /* set the new row's owner's cap. */
            nrows = lp_floor.nrows_;
            new_row = ^lp_floor.rows_[nrows-1];
            lp_floor.adjust_var_bounds(new_row^.owner_, -1, konst_floor);
            if (verbose_) {
                println("floor branch:");
                lp_floor.print();
            }

            /* solve it. */
            lp_floor.solve(threshold);
            if (verbose_) {
                println("floor solve:");
                lp_floor.print();
            }
            if (verbose_) {
                if (lp_floor.is_solved()) {
                    dump(#lp_floor.depth_);
                    z = lp_floor.rows_[0].constant_;
                    dump(#z.numer_);
                    dump(#z.denom_);
                }
            }

            /* short circuit an optimal solution. */
            if (lp_floor.state_ == kSolvedIntegral) {
                z = lp_floor.get_minimum();
                if (z == stop_value) {
                    self <-- lp_floor;
                    return;
                }
                /* update the threshold. */
                if (threshold < 0 || z < threshold) {
                    /* we want to return this solution. */
                    threshold = z;
                    return_floor = true;
                    return_ceil = false;
                }
            }
        }

        if (debug_) {
            println(String + " ceil=" + lp_ceil.state_ + " Z=" + lp_ceil.rows_[0].constant_.fvalue()
                + " floor=" + lp_floor.state_ + " Z=" + lp_floor.rows_[0].constant_.fvalue());
        }

        /*
        decide which branches we need to check.
        they must be fractional.
        and ceil(Z) must be below the threshold.
        */
        check_ceil = false;
        check_floor = false;
        check_floor_first = false;
        if (lp_ceil.state_ == kSolvedFractional) {
            /* check if we can prune the search down this branch. */
            z = lp_ceil.rows_[0].constant_.ivalue();
            if (threshold < 0 || z < threshold) {
                check_ceil = true;
            }
        }
        if (lp_floor.state_ == kSolvedFractional) {
            /* check if we can prune the search down this branch. */
            z = lp_floor.rows_[0].constant_.ivalue();
            if (threshold < 0 || z < threshold) {
                check_floor = true;
            }
        }
        /* decide which to check first. */
        if (check_floor && check_ceil) {
            /* lowest z first. */
            z_ceil = lp_ceil.rows_[0].constant_.fvalue();
            z_floor = lp_floor.rows_[0].constant_.fvalue();
            check_floor_first = (z_floor < z_ceil);
        }

        /* check the chosen one. then the other. */
        while (check_ceil || check_floor) {
            if (check_ceil && check_floor_first == false) {
                check_ceil = false;

                /* the threshold may have changed. recheck it. */
                z = lp_ceil.rows_[0].constant_.ivalue();
                if (threshold < 0 || z < threshold) {

                    lp_ceil.solve_cut_and_branch(threshold);
                    if (verbose_) {
                        println("ceil solve integral:");
                        lp_ceil.print();
                    }

                    if (lp_ceil.state_ == kSolvedIntegral) {
                        /* short circuit an optimal solution. */
                        z = lp_ceil.rows_[0].constant_.ivalue();
                        if (z == stop_value) {
                            //println(String + "ceil hit stop value " + stop_value);
                            self <-- lp_ceil;
                            return;
                        }

                        /* update the threshold. check the other branch. */
                        if (threshold < 0 || z < threshold) {
                            threshold = z;
                            return_ceil = true;
                            return_floor = false;
                        }
                    }
                }
            }
            if (check_floor) {
                check_floor = false;
                check_floor_first = false;

                /* the threshold may have changed. recheck it. */
                z = lp_floor.rows_[0].constant_.ivalue();
                if (threshold < 0 || z < threshold) {

                    lp_floor.solve_cut_and_branch(threshold);
                    if (verbose_) {
                        println("floor solve integral:");
                        lp_floor.print();
                    }

                    if (lp_floor.state_ == kSolvedIntegral) {
                        /* short circuit an optimal solution. */
                        z = lp_floor.rows_[0].constant_.ivalue();
                        if (z == stop_value) {
                            //println(String + "floor hit stop value " + stop_value);
                            self <-- lp_floor;
                            return;
                        }

                        /* update the threshold. check the other branch. */
                        if (threshold < 0 || z < threshold) {
                            threshold = z;
                            return_ceil = false;
                            return_floor = true;
                        }
                    }
                }
            }
        }

        /*
        floor or ceiling found an integral solution under the threshold.
        return that answer.
        */
        if (return_ceil) {
            self <-- lp_ceil;
            return;
        }
        if (return_floor) {
            self <-- lp_floor;
            return;
        }

        /* if either overflowed then we overflowed. */
        if (lp_ceil.state_ == kOverflow || lp_floor.state_ == kOverflow) {
            state_ = kOverflow;
            return;
        }

        /* both failed. we failed. */
        state_ = kInfeasible;
    }

    /*
    return the first fractional user row.
    or -1.
    */
    int find_first_fractional_user_row() {

        /* skip the Z row. */
        for (i : 1..nrows_) {
            row = ^rows_[i];
            owner = row^.owner_;
            var = ^vars_[owner];
            if (var^.user_ == false) {
                continue;
            }
            if (row^.constant_.denom_ != 1) {
                return i;
            }
        }
        return -1;
    }

    /*
    return the row index of the most negative row.
    or -1.
    */
    int find_most_negative_row() {
        pivot_row_idx = -1;
        Rational min_konst;
        min_owner = -1;
        /* skip the Z row. */
        for (i : 1..nrows_) {
            row = ^rows_[i];
            konst = row^.constant_;

            /* not negative. */
            if (konst.numer_ >= 0) {
                continue;
            }

            /* worse. */
            if (konst > min_konst) {
                continue;
            }

            /*
            use var index to break ties.
            not actually bland's rule but similar.
            */
            save_it = false;
            owner = row^.owner_;
            if (pivot_row_idx < 0) {
                save_it = true;
            } else if (min_konst == konst) {
                if (owner < min_owner) {
                    save_it = true;
                }
            }
            if (save_it) {
                pivot_row_idx = i;
                min_konst = konst;
                min_owner = owner;
            }
        }
        return pivot_row_idx;
    }

    /*
    return the row index of the negative row with the lowest var index.
    or -1.
    */
    int find_blands_row() {
        pivot_row_idx = -1;
        min_owner = -1;
        /* skip the Z row. */
        for (i : 1..nrows_) {
            row = ^rows_[i];
            /* not negative. */
            if (row^.constant_.numer_ >= 0) {
                continue;
            }
            /* bland's rule. */
            owner = row^.owner_;
            if (pivot_row_idx < 0 || owner < min_owner) {
                pivot_row_idx = i;
                min_owner = owner;
            }
        }
        return pivot_row_idx;
    }

    /*
    return the row index of the most fractional user variable.
    ie closest to 0.5.
    or -1.

    ==tsc== no. see comment.

    there must be at least one fractional coefficient.
    otherwise the row variable is integral.
    */
    int find_most_fractional_user_row() {
        max_row = -1;
        Rational max_fraction;
        for (pass : 0..<=1) {
            /* skip the Z row. */
            for (row_idx : 1..nrows_) {
                row = ^rows_[row_idx];
                /* not fractional */
                if (row^.constant_.denom_ == 1) {
                    continue;
                }
                /* skip S (and Z) */
                owner = row^.owner_;
                if (owner <= 1) {
                    continue;
                }
                /* not user variable. */
                var = ^vars_[owner];
                if (var^.user_ == false) {
                    continue;
                }
                /*
                ==tsc==
                this doesn't work. at least not yet.
                if we have 2x=3 then all rows have fractional coefficients.
                we return -1.
                which means solved.
                which is wrong.
                */
                /*
                /* ensure there's at least one fractional coefficient. */
                has_fractional_coeff = false;
                for (term : row^.terms_) {
                    if (term^.coeff_.denom_ != 1) {
                        has_fractional_coeff = true;
                        break;
                    }
                }
                if (has_fractional_coeff == false) {
                    continue;
                }
                */

                /* S is always the most fractional. */
                if (owner == 1) {
                    return row_idx;
                }
                /* skip not-costly variables on the first pass. */
                if (pass == 0 && var^.is_costly_ == false) {
                    continue;
                }
                /* find the fraction closest to 0.5. */
                fraction = row^.constant_.fractional_part();
                other = Rational(1) - fraction;
                fraction = math:min(fraction, other);
                if (max_row < 0 || fraction > max_fraction) {
                    max_row = row_idx;
                    max_fraction = fraction;
                }
            }
            if (max_row >= 0) {
                break;
            }
        }
        return max_row;
    }

    /*
    return the row index of the most fractional row with at least two non-zero coefficients.
    ie closest to 0.5.
    or -1.
    */
    int find_most_fractional_row_with_terms() {
        max_row = -1;
        Rational max_fraction;
        /* skip the Z row. */
        for (row_idx : 1..nrows_) {
            row = ^rows_[row_idx];
            /* not fractional */
            if (row^.constant_.denom_ == 1) {
                continue;
            }
            /* count terms. */
            nterms = 0;
            for (term : row^.terms_) {
                if (term^.coeff_.numer_) {
                    ++nterms;
                    if (nterms >= 2) {
                        break;
                    }
                }
            }
            if (nterms < 2) {
                continue;
            }
            /* find the fraction closest to 0.5. */
            fraction = row^.constant_.fractional_part();
            other = Rational(1) - fraction;
            fraction = math:min(fraction, other);
            if (max_row < 0 || fraction > max_fraction) {
                max_row = row_idx;
                max_fraction = fraction;
            }
        }
        return max_row;
    }

    int find_positive_pivot_column(int pivot_row_idx) {
        rowz = ^rows_[0];
        row = ^rows_[pivot_row_idx];
        nterms int = row^.terms_.size();
        pivot_col_idx = -1;
        pivot_owner = -1;
        float64 min_ratio = 0.0;
        for (col_idx : 0..nterms) {
            term = ^row^.terms_[col_idx];
            konst = term^.coeff_.fvalue();
            if (konst <= 0.0) {
                continue;
            }
            termz = ^rowz^.terms_[col_idx];
            konstz = termz^.coeff_.fvalue();
            ratio = konstz / konst;
            owner = termz^.var_idx_;

            /*
            ==tsc==
            it's unlikely but possible equal ratios might have not-equal floats.
            */

            /* apply bland's rule to avoid degenerate cycles. */
            save_it = false;
            if (pivot_col_idx < 0) {
                save_it = true;
            } else if (ratio < min_ratio) {
                save_it = true;
            } else if (ratio == min_ratio) {
                if (owner < pivot_owner) {
                    save_it = true;
                }
            }
            if (save_it) {
                pivot_col_idx = col_idx;
                pivot_owner = owner;
                min_ratio = ratio;
            }
        }
        return pivot_col_idx;
    }

    int find_pivot_column(int pivot_row_idx) {
        rowz = ^rows_[0];
        row = ^rows_[pivot_row_idx];
        nterms int = row^.terms_.size();
        pivot_col_idx = -1;
        pivot_owner = -1;
        float64 min_ratio = 0.0;
        for (col_idx : 0..nterms) {
            term = ^row^.terms_[col_idx];
            if (term^.coeff_.numer_ == 0) {
                continue;
            }
            konst = term^.coeff_.fvalue();
            if (konst < 0.0) {
                konst = - konst;
            }
            termz = ^rowz^.terms_[col_idx];
            konstz = termz^.coeff_.fvalue();
            ratio = konstz / konst;
            owner = termz^.var_idx_;

            /*
            ==tsc==
            it's unlikely but possible equal ratios might have not-equal floats.
            */

            /* apply bland's rule to avoid degenerate cycles. */
            save_it = false;
            if (pivot_col_idx < 0) {
                save_it = true;
            } else if (ratio < min_ratio) {
                save_it = true;
            } else if (ratio == min_ratio) {
                if (owner < pivot_owner) {
                    save_it = true;
                }
            }
            if (save_it) {
                pivot_col_idx = col_idx;
                pivot_owner = owner;
                min_ratio = ratio;
            }
        }
        return pivot_col_idx;
    }

    void pivot(int pivot_row_idx, int pivot_col_idx) {
        pivot_row = ^rows_[pivot_row_idx];
        factor = - pivot_row^.terms_[pivot_col_idx].coeff_.reciprocal();
        //println(String + "multiply row " + pivot_row_idx + " by factor " + factor.fvalue());
        pivot_row^.constant_ *= factor;
        for (term : pivot_row^.terms_) {
            term^.coeff_ *= factor;
        }
        //print();

        nterms int = rows_[0].terms_.size();
        for (row_idx : 0..nrows_) {
            if (row_idx == pivot_row_idx) {
                continue;
            }

            row = ^rows_[row_idx];
            scale = row^.terms_[pivot_col_idx].coeff_;
            if (scale.denom_ == 0) {
                state_ = kOverflow;
                return;
            }
            if (scale.numer_ == 0) {
                continue;
            }
            //println(String + "multiply row " + pivot_row_idx + " by " + scale.fvalue() + " add to row " + row_idx);

            row^.constant_ = pivot_row^.constant_ * scale + row^.constant_;
            for (col_idx : 0..nterms) {
                if (col_idx == pivot_col_idx) {
                    continue;
                }
                pivot_term = ^pivot_row^.terms_[col_idx];
                term = ^row^.terms_[col_idx];
                if (pivot_term^.coeff_.denom_ == 0) {
                    state_ = kOverflow;
                    return;
                }
                if (pivot_term^.coeff_.numer_ == 0) {
                    continue;
                }
                term^.coeff_ = pivot_term^.coeff_ * scale + term^.coeff_;
            }
            //print();

            //println(String + "replace row " + row_idx + " column " + pivot_col_idx + " coefficient");
            term = ^row^.terms_[pivot_col_idx];
            term^.coeff_ = - factor * scale;
            //print();
        }

        //println(String + "replace pivot row " + pivot_row_idx + " column " + pivot_col_idx + " coefficient");
        pivot_row^.terms_[pivot_col_idx].coeff_ = - factor;
        //print();

        //println(String + "swap row column owners.");
        col_owner = pivot_row^.owner_;
        pivot_row^.owner_ = rows_[0].terms_[pivot_col_idx].var_idx_;
        for (rix : 0..nrows_) {
            row = ^rows_[rix];
            row^.terms_[pivot_col_idx].var_idx_ = col_owner;
        }
        //print();
    }

    int count_fractional_user_rows() {
        int count = 0;
        for (rix : 0..nrows_) {
            row = ^rows_[rix];
            /* skip Z,S */
            owner = row^.owner_;
            if (owner <= 1) {
                continue;
            }
            /* must be user var. */
            var = ^vars_[owner];
            if (var^.user_ == false) {
                continue;
            }
            /* must be fractional. */
            if (row^.constant_.denom_ == 1) {
                continue;
            }
            ++count;
        }
        return count;
    }

    void simplify() {
        simplify_equals_rows();
        if (state_ != kUnsolved) {
            return;
        }
        check_numeric_stability();
        if (state_ != kUnsolved) {
            return;
        }
        simplify_bounds();
        if (state_ != kUnsolved) {
            return;
        }
        check_numeric_stability();
        if (state_ != kUnsolved) {
            return;
        }
    }

    /* add the value to all terms in the column. */
    void add_value_to_column(
        int col_idx,
        int value
    ) {
        for (rix : 0..nrows_) {
            row = ^rows_[rix];
            term = ^row^.terms_[col_idx];
            row^.constant_ += term^.coeff_ * value;
        }
    }

    /* remove the column. */
    void remove_column(
        int col_idx
    ) {
        last_col int = rows_[0].terms_.size() - 1;
        for (rix : 0..nrows_) {
            row = ^rows_[rix];
            last_term = ^row^.terms_[last_col];
            row^.terms_[col_idx] = last_term^;
            last_term^.var_idx_ = 0;
            last_term^.coeff_ = 1;
            row^.terms_.resize(last_col);
        }
    }

    void simplify_equals_rows() {
        /*
        update equals rows.
        the row variable is always zero.
        pivot it to a column.
        delete the column.
        */
        for (row_idx : 1..nrows_) {
            row = ^rows_[row_idx];
            if (row^.is_equals_ == false) {
                continue;
            }
            row^.is_equals_ = false;

            /*
            find a pivot column.
            we need to make sure we don't invalidate the z row.
            */
            col_idx = find_z_safe_column(row);
            if (col_idx < 0) {
                /* no safe column. the solution may be infeasible. */
                if (state_ == kInfeasible) {
                    return;
                }
                /* R99 = 0. always true. let simplify_bounds remove the row. */
                continue;
            }

            /* pivot the row and colunn. */
            var_idx = row^.owner_;
            pivot(row_idx, col_idx);
            adjust_var_bounds(var_idx, -1, 0);
            remove_column(col_idx);
        }
    }

    /*
    like find best positive column.
    but we can accept negative coefficients.

    we must choose the smallest absolute value ratio.
    the bad case is when we choose a negative coefficient.
    this could create negative terms in the z row.
    which would invalidate it.
    but if we choose the smallest negative ratio,
    then the only term that is negative is about-to-be-pivoted row variable.
    which is identically zero.
    and that column is about to be deleted.
    */
    int find_z_safe_column(Row^ row) {
        ncols int = row^.terms_.size();
        pivot_col_idx = -1;
        pivot_owner = -1;
        float64 min_ratio = 0.0;
        non_zero_term_exists = false;
        for (col_idx : 0..ncols) {
            /* the row's coefficient must not be zero. */
            term = ^row^.terms_[col_idx];
            if (term^.coeff_.numer_ == 0) {
                continue;
            }
            non_zero_term_exists = true;
            termz = ^rows_[0].terms_[col_idx];
            konst = term^.coeff_.fvalue();
            konstz = termz^.coeff_.fvalue();
            ratio = konstz / konst;
            owner = term^.var_idx_;

            /* search by smallest absolute value. */
            if (ratio < 0.0) {
                ratio = - ratio;
            }

            /* check if we found a better match. */
            save_it = false;
            if (pivot_col_idx < 0) {
                save_it = true;
            } else if (ratio < min_ratio) {
                save_it = true;
            } else if (ratio == min_ratio) {
                if (owner < pivot_owner) {
                    save_it = true;
                }
            }
            if (save_it) {
                pivot_col_idx = col_idx;
                pivot_owner = owner;
                min_ratio = ratio;
            }
        }
        if (pivot_col_idx >= 0) {
            return pivot_col_idx;
        }

        /* we fail. not sure we can actually get here. */
        if (non_zero_term_exists) {
            namer = ^vars_[row^.owner_].name_;
            println(String + "Error: Equals row " + namer^ + " has no column to pivot to.");
            state_ = kInfeasible;
            return -1;
        }

        /* check the constant. */
        if (row^.constant_.numer_ == 0) {
            /* R99 = 0. all good. */
            return -1;
        }

        /* R99 != 0. infeasible. */
        state_ = kInfeasible;
        return -1;
    }

    /*
    simplify bounds until we can't.
    */
    void simplify_bounds() {
        /* limit the number of sweeps. */
        for (i : 0..20) {
            if (state_ == kInfeasible) {
                break;
            }
            changed = simplify_bounds_rows();
            if (changed == false) {
                break;
            }
        }
    }

    /*
    simplify all rows.
    */
    bool simplify_bounds_rows() {
        changed = false;
        /* backwards because we may remove a row. */
        for (ir : (nrows_-1)..>0) {
            if (state_ == kInfeasible) {
                break;
            }
            changed = simplify_bounds_row(ir) || changed;
        }

        if (changed) {
            remove_tight_columns();
        }

        return changed;
    }

    void remove_tight_columns() {
        ncols int = rows_[0].terms_.size();
        for (col_idx : (ncols-1)..>=0) {
            term = ^rows_[0].terms_[col_idx];
            var = ^vars_[term^.var_idx_];
            if (var^.cap_ != 0) {
                continue;
            }

            /*
            ==tsc==
            should we allow the S column to be deleted?
            we're done when S becomes tight.
            so we should notice quickly, right?
            like before someone tries to pivot_S_to_column.
            */
            remove_column(col_idx);
        }
    }

    /*
    simplify one row.
    */
    bool simplify_bounds_row(
        int row_idx
    ) {
        changed = false;

        /*
        we have an equation row:
        R: 10 - X + Y
        which is:
        R.lo <= 10 - X + Y
        R.hi >= 10 - X + Y
        solve for X:
        X <= 10 - R.lo + Y
        X >= 10 - R.hi + Y
        make the less-thans as big as possible.
        make the greater-thans as small as possible.
        X <= 10 - R.lo + Y.hi = X.hi
        X >= 10 - R.hi + Y.lo = X.lo
        repeat for Y:
        Y >= -10 + R.lo + X.lo = Y.lo
        Y <= -10 + R.hi + X.hi = Y.hi

        rewriting the original:
        10 - R - X + Y
        10 - R.lo - X.lo + Y.hi
        10 - R.hi - X.hi + Y.lo
        in order to get any new information -
        at most one of the terms may be unkown.
        if exactly one is unknown (Y.hi) then we can
        solve the equation for the other bound (Y.lo).
        if all of them are known,
        we can solve the equation for the other bound
        of every term.

        use floor for hi and ceil for lo.
        */

        row = ^rows_[row_idx];
        ncols int = rows_[0].terms_.size();

        /*
        klo sums positive terms lo and negative terms hi.
        khi sums positive terms hi and negative terms lo.
        */
        klo = row^.constant_;
        khi = row^.constant_;

        /* count infinites. */
        ninf_lo = 0;
        ninf_hi = 0;
        which_lo = -1;
        which_hi = -1;

        /*
        row variable moves to the rhs.
        gets a coefficient of -1 so flip lo/hi.
        klo += -1 * R.hi
        khi += -1 * R.lo <-- unchanged
        */
        row_owner = row^.owner_;
        row_var = ^vars_[row_owner];
        hi = row_var^.cap_;
        if (hi < 0) {
            ++ninf_lo;
            which_lo = -1;
        } else {
            klo -= hi;
        }

        for (ic : 0..ncols) {
            term = ^row^.terms_[ic];
            numer = term^.coeff_.numer_;
            if (numer == 0) {
                continue;
            }
            if (numer > 0) {
                /*
                klo += X.lo <-- unchanged
                khi += X.hi
                */
                owner = term^.var_idx_;
                hi = vars_[owner].cap_;
                if (hi < 0) {
                    ++ninf_hi;
                    which_hi = ic;
                } else {
                    khi += term^.coeff_ * hi;
                }
            } else {
                /*
                klo += X.hi
                khi += X.lo <-- unchanged
                */
                owner = term^.var_idx_;
                hi = vars_[owner].cap_;
                if (hi < 0) {
                    ++ninf_lo;
                    which_lo = ic;
                } else {
                    klo += term^.coeff_ * hi;
                }
            }
        }

        /*
        ==tsc== what do we do if klo or khi overflow?
        */
        if (klo.denom_ == 0 || khi.denom_ == 0) {
            //println("Error: overflow checking row bounds.");
            return false;
        }

        /*
        remove the row when we're done looking at it.

        when ninf_lo=1 and R.hi is the unkown and klo>=0.
        then the rhs is always positive.
        and the inequality is always satisfied.
        the row is irrelevant.
        */
        must_remove_row = false;

        if (ninf_lo == 1) {
            if (which_lo < 0) {
                /*
                we have this equation:
                klo = 10 - R.hi - X.hi + Y.lo
                where R.hi is the unknown.
                new bounds for R.lo.
                R.lo = 10 - X.hi + Y.lo = klo
                */
                new_lo = klo.ceil();
                if (new_lo >= 0) {
                    changed = adjust_var_bounds(row_var, new_lo, -1) || changed;
                    if (state_ == kInfeasible) {
                        return false;
                    }
                    must_remove_row = true;
                    row^.constant_ -= new_lo;
                }
                //println(String + "==tsc== " + row_var^.name_ + " >= " + new_lo);
            } else {
                /*
                we have this equation:
                klo = 10 - R.hi - X.hi + Y.lo
                where X.hi is the unknown.
                new bounds for X.lo.
                X.lo = 10 - R.hi + Y.lo = klo

                note: the which_lo coefficient is always negative.
                */
                term = ^row^.terms_[which_lo];
                col_var = ^vars_[term^.var_idx_];
                k = - klo / term^.coeff_;
                new_lo = k.ceil();
                if (new_lo >= 0) {
                    changed = adjust_var_bounds(col_var, new_lo, -1) || changed;
                    if (state_ == kInfeasible) {
                        return false;
                    }
                    add_value_to_column(which_lo, new_lo);
                }
                //println(String + "==tsc== " + row_var^.name_ + ": " + col_var^.name_ + " >= " + new_lo);

                /*
                if the which_lo coefficient was positive we'd do this:

                we have this equation:
                klo = 10 - R.hi - X.hi + Y.lo
                where Y.lo is the unknown.
                new bounds for Y.hi.
                Y.hi = - 10 + R.hi + X.hi = - klo
                */
                /*
                k = - klo / term^.coeff_;
                new_cap = k.floor();
                println(String + "==tsc== " + row_var^.name_ + ": " + col_var^.name_ + " <= " + new_cap);
                */
            }
        } else if (ninf_lo == 0) {
            /*
            we have this equation:
            klo = 10 - R.hi - X.hi + Y.lo
            where there are no unknowns.
            new bounds for R.lo.
            R.lo = 10 - X.hi + Y.lo = klo + R.hi
            */
            k = klo + row_var^.cap_;
            new_lo = k.ceil();
            if (new_lo >= 0) {
                changed = adjust_var_bounds(row_var, new_lo, -1) || changed;
                if (state_ == kInfeasible) {
                    return false;
                }
                row^.constant_ -= new_lo;
            }
            //println(String + "==tsc== " + row_var^.name_ + " >= " + new_lo);

            for (col_idx : 0..ncols) {
                term = ^row^.terms_[col_idx];
                numer = term^.coeff_.numer_;
                if (numer == 0) {
                    continue;
                }

                col_var = ^vars_[term^.var_idx_];
                if (numer < 0) {
                    /*
                    we have this equation:
                    klo = 10 - R.hi - X.hi + Y.lo
                    where X.hi is the focus.
                    new bounds for X.lo.
                    X.lo = 10 - R.hi + Y.lo = klo + X.hi
                    */
                    k = - klo / term^.coeff_ + col_var^.cap_;
                    new_lo = k.ceil();
                    if (new_lo > 0) {
                        changed = adjust_var_bounds(col_var, new_lo, -1) || changed;
                        if (state_ == kInfeasible) {
                            return false;
                        }
                        add_value_to_column(col_idx, new_lo);
                    }
                    //println(String + "==tsc== " + row_var^.name_ + ": " + col_var^.name_ + " >= " + new_lo);
                } else {
                    /*
                    we have this equation:
                    klo = 10 - R.hi - X.hi + Y.lo
                    where Y.lo is the focus.
                    new bounds for Y.hi.
                    Y.hi = - 10 + R.hi + X.hi = - klo + Y.lo
                    */
                    k = - klo / term^.coeff_;
                    new_cap = k.floor();
                    if (new_cap < 0) {
                        changed = adjust_var_bounds(col_var, -1, -1) || changed;
                        state_ = kInfeasible;
                        return false;
                    }
                    changed = adjust_var_bounds(col_var, -1, new_cap) || changed;
                    if (state_ == kInfeasible) {
                        return false;
                    }
                    //println(String + "==tsc== " + row_var^.name_ + ": " + col_var^.name_ + " <= " + new_cap);
                }
            }
        }

        if (ninf_hi == 1) {
            /*
            note: which_hi can never be the row variable.
            but if it was we'd do this:

            we have this equation:
            khi = 10 - R.lo - X.lo + Y.hi
            where R.lo is the unknown.
            new bounds for R.hi.
            R.hi = 10 - X.lo + Y.hi = khi
            */
            /*
            new_cap = khi.floor();
            println(String + "==tsc== " + row_var^.name_ + " <= " + new_cap);
            */

            /*
            we have this equation:
            khi = 10 - R.lo - X.lo + Y.hi
            where Y.hi is the unknown.
            new bounds for Y.lo.
            Y.lo = - 10 + R.lo + X.lo = - khi

            note: the which_hi coefficient is always positive.
            */
            term = ^row^.terms_[which_hi];
            col_var = ^vars_[term^.var_idx_];
            k = - khi / term^.coeff_;
            new_lo = k.ceil();
            if (new_lo > 0) {
                changed = adjust_var_bounds(col_var, new_lo, -1) || changed;
                if (state_ == kInfeasible) {
                    return false;
                }
                add_value_to_column(which_hi, new_lo);
            }
            //println(String + "==tsc== " + row_var^.name_ + ": " + col_var^.name_ + " >= " + new_lo);

            /*
            if the which_hi coefficient was negative we'd do this:

            we have this equation:
            khi = 10 - R.lo - X.lo + Y.hi
            where X.lo is the unknown.
            new bounds for X.hi.
            X.hi = 10 - R.lo + Y.hi = khi
            */
            /*
            k = - khi / term^.coeff_;
            new_cap = k.floor();
            println(String + "==tsc== " + row_var^.name_ + ": " + col_var^.name_ + " <= " + new_cap);
            */
        } else if (ninf_hi == 0) {
            /*
            we have this equation:
            khi = 10 - R.lo - X.lo + Y.hi
            where R.lo is the focus.
            new bounds for R.hi.
            R.hi = 10 - X.lo + Y.hi = khi + R.lo
            */
            new_cap = khi.floor();
            if (new_cap < 0) {
                changed = adjust_var_bounds(row_var, -1, -1) || changed;
                state_ = kInfeasible;
                return false;
            }
            changed = adjust_var_bounds(row_var, -1, new_cap) || changed;
            if (state_ == kInfeasible) {
                return false;
            }
            //println(String + "==tsc== " + row_var^.name_ + " <= " + new_cap);

            for (col_idx : 0..ncols) {
                term = ^row^.terms_[col_idx];
                numer = term^.coeff_.numer_;
                if (numer == 0) {
                    continue;
                }

                col_var = ^vars_[term^.var_idx_];
                if (numer > 0) {
                    /*
                    we have this equation:
                    khi = 10 - R.lo - X.lo + Y.hi
                    where Y.hi is the focus.
                    new bounds for Y.lo.
                    Y.lo = - 10 + R.lo + X.lo = - khi + Y.hi
                    */
                    k = - khi / term^.coeff_ + col_var^.cap_;
                    new_lo = k.ceil();
                    if (new_lo > 0) {
                        changed = adjust_var_bounds(col_var, new_lo, -1) || changed;
                        if (state_ == kInfeasible) {
                            return false;
                        }
                        add_value_to_column(col_idx, new_lo);
                    }
                    //println(String + "==tsc== " + row_var^.name_ + ": " + col_var^.name_ + " >= " + new_lo);
                } else {
                    /*
                    we have this equation:
                    khi = 10 - R.lo - X.lo + Y.hi
                    where X.lo is the focus.
                    new bounds for X.hi.
                    X.hi = 10 - R.lo + Y.hi = khi + X.lo
                    */
                    k = - khi / term^.coeff_;
                    new_cap = k.floor();
                    if (new_cap < 0) {
                        changed = adjust_var_bounds(col_var, -1, -1) || changed;
                        state_ = kInfeasible;
                        return false;
                    }
                    changed = adjust_var_bounds(col_var, -1, new_cap) || changed;
                    if (state_ == kInfeasible) {
                        return false;
                    }
                    //println(String + "==tsc== " + row_var^.name_ + ": " + col_var^.name_ + " <= " + new_cap);
                }
            }
        }

        if (must_remove_row) {
            if (row_var^.user_ == false) {
                remove_row(row_idx);
            }
        }

        return changed;
    }

    int get_minimum() {
        /* ==tsc== should we require solved integral? */
        if (is_solved() == false) {
            return -1;
        }
        return rows_[0].constant_.ivalue();
    }

    int get_value(Var^ var) {
        /* ==tsc== should we allow solved fractional? */
        if (state_ != kSolvedIntegral) {
            return -1;
        }
        idx = var^.idx_;
        nvars int = vars_.size();
        if (idx < 0 || idx >= nvars) {
            return -1;
        }
        vi = ^vars_[idx];
        return vi^.lo_;
    }

    /* return the (lo,hi) bounds of the variable. */
    (int, int) get_bounds(Var^ var) {
        idx = var^.idx_;
        nvars int = vars_.size();
        if (idx < 0 || idx >= nvars) {
            return (-1, -1);
        }
        vi = ^vars_[idx];
        lo = vi^.lo_;
        hi = lo + vi^.cap_;
        return (lo, hi);
    }

    /* return the name of the variable. */
    String^ get_name(Var^ var) {
        idx = var^.idx_;
        nvars int = vars_.size();
        if (idx < 0 || idx >= nvars) {
            return nullptr;
        }
        vi = ^vars_[idx];
        return ^vi^.name_;
    }

    /* check if a fractional sollution happens to be integral. */
    void set_solved_integral() {
        if (state_ != kSolvedFractional) {
            return;
        }

        /* check for overflow. */
        check_numeric_stability();
        if (state_ == kOverflow) {
            return;
        }

        /* find a fractional row. */
        row_idx = find_first_fractional_user_row();
        if (row_idx >= 0) {
            return;
        }
        if (verbose_) {
            dump(#row_idx);
        }

        state_ = kSolvedIntegral;

        /* set the values for row variables. */
        for (rix : 0..nrows_) {
            row = ^rows_[rix];
            owner = row^.owner_;
            var = ^vars_[owner];
            value = row^.constant_.numer_;
            adjust_var_bounds(var, value, 0);
        }

        /* zero cap for non-row variables. */
        for (var : vars_) {
            var^.cap_ = 0;
        }
    }

    /* experimental solver. */
    void solve_experimental(int threshold) {

        solve(threshold);
        LP lp;
        if (state_ == kSolvedFractional) {
            //print();

            /* brute force search for a lucky integral solution. */
            s = ^vars_[1];
            lo = rows_[0].constant_.ivalue();
            hi = s^.lo_ + s^.cap_;
            int iter = 0;
            for (iter : lo..<=hi) {
                //dump(#iter);
                lp = self;
                lp.pivot_S_to_column();
                /* S == iter */
                row = Expr + Var(1) + eq + iter;
                lp.add_row(row);
                lp.solve(threshold);
                //dump(#lp.state_);
                //lp.print();
                if (lp.state_ == kSolvedIntegral) {
                    break;
                }
            }

            if (iter > lo) {
                //println(##line);
                lp = self;
                lp.pivot_S_to_column();
                row = Expr + Var(1) + lte + iter;
                lp.add_row(row);
                row = Expr + Var(1) + gte + lo;
                lp.add_row(row);
                lp.solve(threshold);
                //println(##line);
                lp.solve_integral();
                //dump(#lp.state_);
                //lp.print();
            }

            if (lp.state_ == kSolvedIntegral) {
                self <-- lp;
            } else {
                state_ = kInfeasible;
            }

            /*
            binary search with pivot-only solutions doesn't exactly work.
            it find integral solutions by luck.
            */
            /*
            s = ^vars_[1];
            lo = rows_[0].constant_.ivalue();
            hi = s^.lo_ + s^.cap_;
            for (iter : 0..10) {
                dump(#iter);
                dump(#hi);
                dump(#lo);
                mid = (hi + lo) / 2;
                if (mid == lo) {
                    println(String + "solution is: " + hi);
                    break;
                }
                dump(#mid);
                lp = self;
                lp.pivot_S_to_column();
                /* S >= mid */
                row = Expr + Var(1) + gte + mid;
                lp.add_row(row);
                /* S <= hi */
                row = Expr + Var(1) + lt + hi;
                lp.add_row(row);
                lp.solve(threshold);
                dump(#lp.state_);
                lp.print();
                if (lp.state_ == kSolvedIntegral) {
                    z = lp.get_minimum();
                    if (z > mid) {
                        dump(#z);
                        break;
                    }
                    hi = mid;
                } else {
                    lo = mid;
                }
            }
            */
        }
    }
}

} /*slids*/

/* find gcd. */
int64 find_gcd(int64 n, int64 d) {
    if (n == 0 || d == 0) {
        return 1;
    }
    a = n;
    b = d;
    while (b) {
        r = a % b;
        a = b;
        b = r;
    }
    if (a < 0) {
        a = -a;
    }
    return a;
}
