/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
range (score) electoral method.
*/

import slids.string;
import slids.vector;
import range;
import method;
import runner;
import settings;
alias slids;

/*
find the range (score) voting winner.
assign a range based on utilities for each block.
*/
ElectoralMethod : RangeMethod() {

    _() { }
    virtual ~() { }

    virtual void find_winner(
        bool quiet = kQuiet
    ) {
        int ncandidates = g_runner.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;

        /* initialize rating for each candidate. */
        Vector<float64> ratings;
        ratings.resize(ncandidates);
        for (i : 0..ncandidates) {
            ratings[i] = 0.0;
        }

        /* for each voter bloc. */
        for (it : bloc_map^) {
            float64 first = it^.bloc_.utilities_[0];
            float64 last = it^.bloc_.utilities_[ncandidates-1];
            float64 denom = first - last;

            for (i : 0..ncandidates) {
                float64 utility = it^.bloc_.utilities_[i];
                float64 rating = (utility - last) / denom;
                int which = it^.rankings_[i];
                ratings[which] += rating * (float64=it^.bloc_.size_);
            }
        }

        /* find the largest rating. */
        winner_ = -1;
        float64 max = -1.0;
        for (i : 0..ncandidates) {
            float64 rating = ratings[i];
            if (max < rating ) {
                winner_ = i;
                max = rating;
            }
        }

        /* accumulate the utility. */
        candidate = ^candidates^[winner_];
        total_utility_ += candidate^.utility_;

        /* accumulate correlations. */
        if (winner_ == g_runner.guthrie_.winner_) {
            ++is_winner_;
        }
    }

    /*
    pre-requisite: quantize utilities to 0..10.
    minions bullet vote favorite 10 and all others 0.
    algorithm is similar to approval.
    */
    virtual void strategic_voting() {
/*
        /*
        W is the honest winner.
        A is the villain.
        a majority prefer W>A.
        we're looking for an AB runoff where A>B pairwise.

        the pool of minions prefer A>W.
        some minions are honest the rest are strategic.
        each bloc may hold multiple approval strategies.
        so we need multiple honest minion variables per bloc.
        strategic minions all vote the same way: approve A+B.
        */

        ncandidates = g_runner.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;

        Vector<LP:Expr> approval_exprs;
        approval_exprs.reserve(ncandidates);
        Vector<LP:Expr> constraints;

        /*
        we're looking for the minimum number of strategic
        voters it would take to replace the honest winner
        with a min/maxxing villain candidate.
        */
        villain = -1;
        min_minions = -1;

        /* try every candidate in the search order. */
        for (a : 0..ncandidates) {
            if (a == winner_) {
                continue;
            }

            /*
            if A beats W (the winner) then strategically voting
            to make A the winner is good strategic voting.
            we're looking for bad strategic voting.
            */
            a_beats_w = g_runner.pairwise_.is_winner(a, winner_);
            if (a_beats_w) {
                continue;
            }

            /*
            we need an an AB runoff.
            if we have an AW runoff, A loses.
            we need to find B who loses to A.
            */
            for (b : 0..ncandidates) {
                /* B cannot be A W or beat A head to head. */
                if (b == winner_) {
                    continue;
                }
                if (b == a) {
                    continue;
                }
                b_beats_a = g_runner.pairwise_.is_winner(b, a);
                if (b_beats_a) {
                    continue;
                }

                /* begin linear programming. */
                LP lp;

                /*
                do a bunch of things at once.
                accumulate the approvals from W>A voters and honest minions.
                create honest minion variables for A>W blocs.
                constrain honest minions to their sub-bloc size.
                accumulate the pool size constraint:
                    honest minions + strategic minions = pool size
                    pool size - honest minions - strategic mininons = 0
                */
                approval_exprs.clear();
                approval_exprs.resize(ncandidates);
                constraints.clear();
                LP:Expr pool_expr;
                honest_counter = 0;
                for (it : bloc_map^) {
                    for (which : it^.rankings_) {
                        if (which == winner_) {
                            /* count approvals from W>A voters. */
                            for (i : 0..ncandidates) {
                                approvals = it^.bloc_.approvals_[i];
                                if (approvals == 0) {
                                    break;
                                }
                                c = it^.rankings_[i];
                                approval_exprs[c] += approvals;
                            }
                            break;
                        }
                        if (which == a) {
                            /*
                            subdivide this bloc into several sub-blocs of honest minions.
                            for example: approvals = 50,30,5,0,0.
                            H0 has 50-30 votes for the candidate ranked 0.
                            H1 has 30-5 votes for the candidates ranked 0,1.
                            H2 has 5-0 votes for the candidates ranked 0,1,2.
                            */
                            for (i : 0..ncandidates) {
                                /* approvals for this sub bloc. */
                                approvals = it^.bloc_.approvals_[i];
                                if (approvals == 0) {
                                    break;
                                }
                                if (i+1 < ncandidates) {
                                    approvals -= it^.bloc_.approvals_[i+1];
                                }
                                if (approvals == 0) {
                                    continue;
                                }

                                /*
                                some voters are already voting correctly.
                                count them directly.
                                no need to add a variable.
                                */
                                if (i == 1) {
                                    bits = 1 << it^.rankings_[0];
                                    bits |= 1 << it^.rankings_[1];
                                    ab = (1 << a) | (1 << b);
                                    if (bits == ab) {
                                        approval_exprs[a] += approvals;
                                        approval_exprs[b] += approvals;
                                        pool_expr -= approvals;
                                        continue;
                                    }
                                }

                                /* honest minions are not-costly. */
                                name = String + "h" + honest_counter;
                                honest_counter++;
                                var = lp.add_var(name, false);

                                /* add the honest minions to the approvals. */
                                for (k : 0..<=i) {
                                    c = it^.rankings_[k];
                                    approval_exprs[c] += var;
                                }

                                /* honest minions are limited. */
                                row = constraints.append();
                                row^ = LP:Expr + var + LP:lte + approvals;

                                /* remove the honest minions from the pool. */
                                pool_expr -= var;
                            }
                            /* add the bloc size to the pool. */
                            pool_expr += it^.bloc_.size_;
                            break;
                        }
                    }
                }

                /* add the strategic minions to counts for A and B. */
                strategic_minions_var = lp.get_cost_var();
                approval_exprs[a] += strategic_minions_var;
                approval_exprs[b] += strategic_minions_var;

                /* subtract strategic minions from the pool. */
                pool_expr -= strategic_minions_var;

                /* add the honest minion bloc size constraints. */
                for (row : constraints) {
                    lp.add_row(row^);
                }

                /* add the pool size constraint. twice cause equality. */
                row = pool_expr + LP:gte + 0;
                lp.add_row(row);
                row = pool_expr + LP:lte + 0;
                lp.add_row(row);

                /* A and B must have more approvals than all other candidates. */
                for (c : 0..ncandidates) {
                    if (c == a) {
                        continue;
                    }
                    if (c == b) {
                        continue;
                    }
                    row = approval_exprs[a] + gt_or_gte(a,c) + approval_exprs[c];
                    lp.add_row(row);
                    row = approval_exprs[b] + gt_or_gte(b,c) + approval_exprs[c];
                    lp.add_row(row);
                }

                /* find a solution. */
                lp.solve();
                lp.solve_integral(min_minions);

                /* every solution is better. save it. */
                if (lp.solved_) {
                    villain = a;
                    min_minions = lp.get_minimum();
                }
            }
        }

        /* no villain. */
        if (villain < 0) {
            return;
        }

        namev = candidates^[villain].name_;
        println(String + " " + name_ + ": " + namev + " needs " + min_minions
            + " voters to vote strategically.");

        ++nvillains_;
        nminions_ += min_minions;
*/
    }

    virtual void print_strategic_results() {
        ElectoralMethod:print_strategic_results();
        if (kExplainStrategies) { void;
            println("  W>A and A>B pairwise. A>W voters switch to approve A+B.");
        }
    }
}
