/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
range (score) electoral method.
*/

import slids.dump;
import slids.string;
import slids.vector;
import method;
import range;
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
        bool quiet
    ) {
        ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;

        /* initialize rating for each candidate. */
        Vector<int> ratings;
        ratings.resize(ncandidates);
        for (p^ : ratings) {
            p^ = 0;
        }

        /* convert utilities to scores. */
        set_scores(10);

        /* accumulate the total scores. */
        for (it : bloc_map^) {
            for (i : 0..ncandidates) {
                score = it^.bloc_.scores_[i];
                which = it^.rankings_[i];
                ratings[which] += score * it^.bloc_.size_;
            }
        }

        /* find the largest rating. */
        winner_ = -1;
        max = -1;
        for (i : 0..ncandidates) {
            rating = ratings[i];
            if (max < rating ) {
                winner_ = i;
                max = rating;
            }
        }

        /* accumulate the utility. */
        candidate = ^candidates^[winner_];
        total_utility_ += candidate^.utility_;
    }

    virtual void strategic_voting() {
        /*
        W is the honest winner.
        A is the villain if a majority prefer W>A.
        A is the hero if a majority prefer A>W.

        the pool of minions prefer A>W.
        some minions are honest the rest are strategic.
        strategic minions all rate candidates the same way:
        A = 10, all others = 0.
        */

        ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;

        LP lp;
        Vector<LP:Expr> rating_exprs;
        rating_exprs.reserve(ncandidates);
        Vector<LP:Expr> constraints;

        /* convert utilities to scores. */
        set_scores(10);

        /*
        we're looking for the minimum number of strategic
        voters it would take to replace the honest winner
        with a min/maxxing villain or hero candidate.
        */
        villain = -1;
        min_minions = -1;
        hero = -1;
        min_angels = -1;

        /* try every candidate in the search order. */
        for (a : 0..ncandidates) {
            if (a == winner_) {
                continue;
            }
            //dump(#a);
            //lp.verbose_ = (a == 2);

            /*
            if A beats W (the winner) then strategically voting
            to make A the winner is good strategic voting.
            otherwise it's bad strategic voting.
            */
            a_beats_w = g_runner.pairwise_.is_winner(a, winner_);

            /* begin linear programming. */
            lp.reset();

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
                for (which : it^.rankings_) {
                    if (which == winner_) {
                        /* count ratings from W>A voters. */
                        for (i : 0..ncandidates) {
                            score = it^.bloc_.scores_[i];
                            c = it^.rankings_[i];
                            rating_exprs[c] += it^.bloc_.size_ * score;
                        }
                        break;
                    }
                    if (which == a) {
                        /* honest minions are not-costly. */
                        name = String + "h" + it^.rankings_.to_string();
                        var = lp.add_var(name, false);

                        /* count rankings from honest minions. */
                        for (i : 0..ncandidates) {
                            score = it^.bloc_.scores_[i];
                            c = it^.rankings_[i];
                            rating_exprs[c] += (LP:Expr=var) * score;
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
            if (a_beats_w) {
                lp.solve_integral(min_angels);
            } else {
                lp.solve_integral(min_minions);
            }

            /* every solution is better. save it. */
            if (lp.solved_integral_) {
                if (a_beats_w) {
                    hero = a;
                    min_angels = lp.get_minimum();
                } else {
                    villain = a;
                    min_minions = lp.get_minimum();
                }
            }
        }

        /* save stats for villains. */
        if (villain >= 0) {
            namev = candidates^[villain].name_;
            println(String + " " + name_ + " (worse): " + namev + " needs " + min_minions
                + " voters to bullet vote " + namev + ".");

            ++nvillains_;
            nminions_ += min_minions;

            cw = g_runner.condorcet_.winner_;
            if (cw >= 0 && cw == winner_) {
                ++ncondorcet_upsets_;
            }
        }

        /* save stats for heroes. */
        if (hero >= 0) {
            nameh = candidates^[hero].name_;
            println(String + " " + name_ + " (better): " + nameh + " needs " + min_angels
                + " voters to bullet vote " + nameh + ".");

            ++nheroes_;
            nangels_ += min_angels;
        }
    }

    virtual void print_strategic_results() {
        ElectoralMethod:print_strategic_results();
        if (g_settings.explain_strategies_) { void;
            println("  W>A pairwise. A>W voters switch to 10 for A and 0 for all others.");
        }
    }
}
