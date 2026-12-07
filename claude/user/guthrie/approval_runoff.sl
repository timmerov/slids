/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
approval runoff electoral method.
*/

import slids.string;
import slids.vector;
import approval_runoff;
import method;
import runner;
import settings;
alias slids;

/*
find the two round approval winner where the top two have a runoff.
use the approvals stored when the bloc was created.
*/
ElectoralMethod : ApprovalRunoffMethod() {

    _() { }
    virtual ~() { }

    virtual void find_winner(
        bool quiet
    ) {
        int ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;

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

        /* find the second largest approval. */
        approvals[winner_] = 0;
        int second = -1;
        max = -1;
        for (i : 0..ncandidates) {
            int approval = approvals[i];
            if (max < approval ) {
                second = i;
                max = approval;
            }
        }

        /* find the head to head winner. */
        upset = g_runner.pairwise_.is_winner(second, winner_);

        /* overwrite the winner. */
        if (upset) {
            winner_ = second;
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
        we're looking for an AB runoff where A>B pairwise.

        the pool of minions prefer A>W.
        some minions are honest the rest are strategic.
        each bloc may hold multiple approval strategies.
        so we need multiple honest minion variables per bloc.
        strategic minions all vote the same way: approve A+B.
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
        villainb = -1;
        min_minions = -1;
        hero = -1;
        herob = -1;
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

            /*
            we need an an AB runoff.
            if we have an AW runoff, A loses.
            we need to find B who loses to A.
            */
            for (b : 0..ncandidates) {
                /*
                B can be W.
                if A>W then an AW runoff is a winning strategy.
                if W>A then the B(=W) beats A check rejects this B(=W).
                */

                /* B cannot be A or beat A head to head. */
                if (b == a) {
                    continue;
                }
                b_beats_a = g_runner.pairwise_.is_winner(b, a);
                if (b_beats_a) {
                    continue;
                }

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
                if (a_beats_w) {
                    lp.solve_integral(min_angels);
                } else {
                    lp.solve_integral(min_minions);
                }

                /* every solution is better. save it. */
                if (lp.solved_integral_) {
                    if (a_beats_w) {
                        hero = a;
                        herob = b;
                        min_angels = lp.get_minimum();
                    } else {
                        villain = a;
                        villainb = b;
                        min_minions = lp.get_minimum();
                    }
                }
            }
        }

        /* save stats for villains. */
        if (villain >= 0) {
            namev = candidates^[villain].name_;
            nameb = candidates^[villainb].name_;
            println(String + " " + name_ + " (worse): " + namev + " needs " + min_minions
                + " voters to approve " + namev + " and " + nameb + ".");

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
            nameb = candidates^[herob].name_;
            println(String + " " + name_ + " (better): " + nameh + " needs " + min_angels
                + " voters to approve " + nameh + " and " + nameb + ".");

            ++nheroes_;
            nangels_ += min_angels;
        }
    }

    virtual void print_strategic_results() {
        ElectoralMethod:print_strategic_results();
        if (g_settings.explain_strategies_) { void;
            println("  A>W voters switch to approve A+B.");
        }
    }
}
