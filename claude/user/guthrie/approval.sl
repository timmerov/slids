/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
approval electoral method.
*/

import slids.string;
import slids.vector;
import approval;
import method;
import runner;
import settings;
alias slids;

/*
find the approval winner.
use the approvals stored when the bloc was created.
*/
ElectoralMethod : ApprovalMethod() {

    _() { }
    virtual ~() { }

    virtual void find_winner(
        bool quiet
    ) {
        int ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;
        int nvoters = g_settings.nvoters_;

        /* initialize number of approvals for each candidate. */
        Vector<int> approvals;
        approvals.reserve(ncandidates);
        approvals.resize(ncandidates);
        for (i : 0..ncandidates) {
            approvals[i] = 0;
        }

        /* for each voter bloc. */
        for (it : bloc_map^) {
            for (i : 0..ncandidates) {
                int which = it^.rankings_[i];
                approvals[which] += it^.bloc_.approvals_[i];
            }
        }

        /* find the largest approval. */
        winner_ = -1;
        int max = -1;
        for (i : 0..ncandidates) {
            int approval = approvals[i];
            if (max < approval ) {
                winner_ = i;
                max = approval;
            }
        }

        /*
        what does approval do when there is no majority winner?
        we use the plurality winner.
        log it. ship it.
        */
        candidate = ^candidates^[winner_];
        majority = nvoters/2 + 1;
        if (max < majority) {
            println(String + candidate^.name_ + " has a plurality (" + max +
                ") but not a majority (" + majority + ") of approval votes.");
        }

        /* accumulate the utility. */
        total_utility_ += candidate^.utility_;
    }

    virtual void strategic_voting() {
        /*
        W is the honest winner.
        A is the villain if a majority prefer W>A.
        A is the hero if a majority prefer A>W.

        the pool of minions prefer A>W.
        some minions are honest the rest are strategic.
        each bloc may hold multiple approval strategies.
        so we need multiple honest minion variables per bloc.
        strategic minions all vote the same way: approve only A.
        */

        ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;

        LP lp;
        Vector<LP:Expr> approval_exprs;
        approval_exprs.reserve(ncandidates);
        Vector<LP:Expr> constraints;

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
                            if (i == 0 && it^.rankings_[0] == a) {
                                approval_exprs[a] += approvals;
                                pool_expr -= approvals;
                                continue;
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

            /* add the strategic minions to A's count. */
            strategic_minions_var = lp.get_cost_var();
            approval_exprs[a] += strategic_minions_var;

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

            /* A must have more approvals than all other candidates. */
            for (c : 0..ncandidates) {
                if (c == a) {
                    continue;
                }
                row = approval_exprs[a] + gt_or_gte(a,c) + approval_exprs[c];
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
                + " voters to vote strategically.");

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
                + " voters to vote strategically.");

            ++nheroes_;
            nangels_ += min_angels;
        }
    }

    virtual void print_strategic_results() {
        ElectoralMethod:print_strategic_results();
        if (g_settings.explain_strategies_) { void;
            println("  A>W voters switch to approve only A.");
        }
    }
}
