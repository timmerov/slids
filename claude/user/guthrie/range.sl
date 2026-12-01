/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
range (score) electoral method.
*/

import slids.algorithm;
import slids.math;
import slids.string;
import slids.vector;
import range;
import method;
import runner;
import settings;
alias slids;

/*
find the range (score) voting winner.
assign a range based on quantized utilities for each bloc.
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
            /* scale from 0..10 which is 11 divisions. */
            denom /= 11.0;

            for (i : 0..ncandidates) {
                float64 utility = it^.bloc_.utilities_[i];
                float64 rating = (utility - last) / denom;
                quantized int = math:floor(rating);
                quantized = math:clamp(quantized, 0, 10);

                int which = it^.rankings_[i];
                ratings[which] += quantized * (float64=it^.bloc_.size_);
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

    virtual void strategic_voting() {
        /*
        W is the honest winner.
        A is the villain.
        a majority prefer W>A.

        the pool of minions prefer A>W.
        some minions are honest the rest are strategic.
        strategic minions all rate candidates the same way:
        A = 10, all others = 0.
        */

        ncandidates = g_runner.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;

        Vector<LP:Expr> rating_exprs;
        rating_exprs.reserve(ncandidates);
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

            /* begin linear programming. */
            LP lp;

            /*
            do a bunch of things at once.
            accumulate the ratings from W>A voters and honest minions.
            create honest minion variables for A>W blocs.
            constrain honest minions to their sub-bloc size.
            accumulate the pool size constraint:
                honest minions + strategic minions = pool size
                pool size - honest minions - strategic mininons = 0
            */
            rating_exprs.clear();
            rating_exprs.resize(ncandidates);
            constraints.clear();
            LP:Expr pool_expr;
            for (it : bloc_map^) {
                first = it^.bloc_.utilities_[0];
                last = it^.bloc_.utilities_[ncandidates-1];
                denom = first - last;
                /* scale from 0..10 which is 11 divisions. */
                denom /= 11.0;

                for (which : it^.rankings_) {
                    if (which == winner_) {
                        /* count ratings from W>A voters. */
                        for (i : 0..ncandidates) {
                            utility = it^.bloc_.utilities_[i];
                            rating = (utility - last) / denom;
                            quantized int = math:floor(rating);
                            quantized = math:clamp(quantized, 0, 10);
                            c = it^.rankings_[i];
                            rating_exprs[c] += it^.bloc_.size_ * quantized;
                        }
                        break;
                    }
                    if (which == a) {
                        /* honest minions are not-costly. */
                        name = String + "h" + it^.rankings_.to_string();
                        var = lp.add_var(name, false);

                        /* count rankings from honest minions. */
                        for (i : 0..ncandidates) {
                            utility = it^.bloc_.utilities_[i];
                            rating = (utility - last) / denom;
                            quantized int = math:floor(rating);
                            quantized = math:clamp(quantized, 0, 10);
                            c = it^.rankings_[i];
                            rating_exprs[c] += (LP:Expr=var) * quantized;
                        }

                        /* honest minions are limited. */
                        row = constraints.append();
                        row^ = LP:Expr + var + LP:lte + it^.bloc_.size_;

                        /* add the bloc size to the pool. */
                        pool_expr += it^.bloc_.size_;

                        /* remove the honest minions from the pool. */
                        pool_expr -= var;
                        break;
                    }
                }
            }

            /* add the strategic minions to ratings for A */
            strategic_minions_var = lp.get_cost_var();
            rating_exprs[a] += (LP:Expr=strategic_minions_var) * 10;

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

            /* A must have a higher total rating than all other candidates. */
            for (c : 0..ncandidates) {
                if (c == a) {
                    continue;
                }
                row = rating_exprs[a] + gt_or_gte(a,c) + rating_exprs[c];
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

        /* no villain. */
        if (villain < 0) {
            return;
        }

        namev = candidates^[villain].name_;
        println(String + " " + name_ + ": " + namev + " needs " + min_minions
            + " voters to vote strategically.");

        ++nvillains_;
        nminions_ += min_minions;
    }

    virtual void print_strategic_results() {
        ElectoralMethod:print_strategic_results();
        if (kExplainStrategies) { void;
            println("  W>A pairwise. A>W voters switch to 10 for A and 0 for all others.");
        }
    }
}
