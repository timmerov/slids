/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
plurality runoff electoral method.
*/

import slids.dump;
import slids.string;
import+ slids.vector;
import method;
import plurality_runoff;
import runner;
import settings;
alias slids;

/*
find the plurality runoff winner.
if there is no majority, then the top two go head to head.
*/
ElectoralMethod : PluralityRunoffMethod() {
    _() { }
    virtual ~() { }

    virtual void find_winner(
        bool quiet
    ) {
        ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;
        nvoters = g_settings.nvoters_;

        Vector<int> counts;
        counts.resize(ncandidates);

        /* clear the counts. */
        for (p^ : counts) {
            p^ = 0;
        }

        /* sum the votes. */
        for (it : bloc_map^) {
            int first = it^.rankings_[0];
            counts[first] += it^.bloc_.size_;
        }

        /* find the winner. */
        winner_ = -1;
        int votes = -1;
        for (i : 0..ncandidates) {
            int count = counts[i];
            if (count > votes) {
                winner_ = i;
                votes = count;
            }
        }

        /* go to the runoff if no majority. */
        if (2*votes <= nvoters) {
            /* remove the winner from the counts. */
            counts[winner_] = 0;

            /* find the second place finisher. */
            int second = -1;
            votes = -1;
            for (i : 0..ncandidates) {
                int count = counts[i];
                if (count > votes) {
                    second = i;
                    votes = count;
                }
            }

            /* find the head to head winner. */
            upset = g_runner.pairwise_.is_winner(second, winner_);

            /* overwrite the winner. */
            if (upset) {
                winner_ = second;
            }
        }

        /* accumulate the utility. */
        candidate = ^candidates^[winner_];
        total_utility_ += candidate^.utility_;
    }

    virtual void strategic_voting() {
        ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;
        nvoters = g_settings.nvoters_;

        /*
        quick feasibility test.
        if W has > 1/3 of the votes the election cannot be stolen.
        */
        safe_from_villain = false;
        wvotes = 0;
        for (it : bloc_map^) {
            which = it^.rankings_[0];
            if (which == winner_) {
                wvotes += it^.bloc_.size_;
            }
        }
        if (3*wvotes > nvoters) {
            safe_from_villain = true;
        }

        Vector<int> counts;
        Vector<int> pools;
        counts.resize(ncandidates);
        pools.resize(ncandidates);

        Minion(
            int x_,
            LP:Var xa_,
            LP:Var xb_
        ) { }
        alias Minions = Vector<Minion>;
        Minions minions;
        minions.reserve(ncandidates);

        /*
        we're looking for the minimum number of strategic
        voters it would take to replace the honest winner
        with a min/maxxing villain or hero candidate.
        */
        reset_hero_villain();

        for (a : 0..ncandidates) {
            if (a == winner_) {
                continue;
            }
            //dump(#a);

            /*
            if A beats W (the winner) then strategically voting
            to make A the winner is good strategic voting.
            otherwise it's bad strategic voting.
            */
            is_hero_ = g_runner.pairwise_.is_winner(a, winner_);

            /* apply the quick feasibility check. */
            if (is_hero_ == false) {
                if (safe_from_villain) {
                    continue;
                }
            }

            /*
            we need an an AB runoff.
            if A is a villain and we have an AW runoff, A loses.
            if A is a hero then B can be W.
            we need to find B who loses to A.
            */
            for (b : 0..ncandidates) {
                /* B cannot be A or beat A head to head. */
                if (b == a) {
                    continue;
                }
                b_beats_a = g_runner.pairwise_.is_winner(b, a);
                if (b_beats_a) {
                    continue;
                }

                /*
                solve this using linear programming.
                we need to know the total vote counts for every candidate.
                we need to know the number of X voters that prefer A>W.
                this set the size of the pool we can recruit minions from.

                A = counts[a]
                B = counts[b]
                W = counts[w]
                X = counts[x]
                XAW = pools[x]
                note: there may be multiple X's.
                */

                /* clear the counts. */
                for (p^ : counts) {
                    p^ = 0;
                }
                for (p^ : pools) {
                    p^ = 0;
                }

                /* re-count the votes. */
                for (it : bloc_map^) {
                    first = it^.rankings_[0];
                    counts[first] += it^.bloc_.size_;

                    /* add voters who rank A>W to a pool. */
                    for (which : it^.rankings_) {
                        if (which == a) {
                            pools[first] += it^.bloc_.size_;
                            break;
                        }
                        if (which == winner_) {
                            break;
                        }
                    }
                }

                /*
                linear programming variables:
                AB shifts votes from A to B.
                BA shifts votes from B to A.
                XA shifts votes from X to A.
                XB shifts votes from X to B.
                note: there may be multiple X's.
                */
                lp_.reset();
                ab = lp_.add_var(String + candidates^[a].name_ + candidates^[b].name_);
                ba = lp_.add_var(String + candidates^[b].name_ + candidates^[a].name_);
                minions.clear();
                for (x : 0..ncandidates) {
                    /* skip candidates A,B,W. */
                    if (x == a || x == b || x == winner_) {
                        continue;
                    }

                    minion = minions.append();
                    minion^.x_ = x;
                    minion^.xa_ = lp_.add_var(String + candidates^[x].name_ + candidates^[a].name_);
                    minion^.xb_ = lp_.add_var(String + candidates^[x].name_ + candidates^[b].name_);
                }

                /*
                linear programming equations:

                A,B must finish 1st or 2nd.
                A - AB + BA + sum XA > W (unless B is W)
                A - AB + BA + sum XA > X - XA - XB
                B + AB - BA + sum XB > W (unless B is W)
                B + AB - BA + sum XB > X - XA - XB

                B cannot have a majority.
                B < votes/2 + 1

                votes shifted from A,B,X are limited:
                AB <= A
                BA <= BAW
                XA + XB <= XAW
                */
                suma = LP:Expr + counts[a] - ab + ba;
                sumb = LP:Expr + counts[b] + ab - ba;
                for (minion : minions) {
                    suma += minion^.xa_;
                    sumb += minion^.xb_;
                }

                /*
                A must beat W.
                we do not need A beats B.
                so don't add this row when B=W.
                */
                if (b != winner_) {
                    rowaw = suma + gt_or_gte(a, winner_) + counts[winner_];
                    lp_.add_row(rowaw);
                }
                /* B must beat W. skip when B=W. */
                if (b != winner_) {
                    rowbw = sumb + gt_or_gte(b, winner_) + counts[winner_];
                    lp_.add_row(rowbw);
                }

                /* B may not have a majority. otherwise they win. */
                majority = nvoters/2 + 1;
                rowb = sumb + LP:lt + majority;
                lp_.add_row(rowb);

                /* ab and ba constraints. */
                rowab = LP:Expr + ab + LP:lte + counts[a];
                lp_.add_row(rowab);
                rowba = LP:Expr + ba + LP:lte + pools[b];
                lp_.add_row(rowba);
                for (minion : minions) {
                    x = minion^.x_;
                    sumx = LP:Expr + counts[x] - minion^.xa_ - minion^.xb_;
                    rowax = suma + gt_or_gte(a,x) + sumx;
                    rowbx = sumb + gt_or_gte(b,x) + sumx;
                    lp_.add_row(rowax);
                    lp_.add_row(rowbx);
                    rowxab = LP:Expr + minion^.xa_ + minion^.xb_ + LP:lte + pools[x];
                    lp_.add_row(rowxab);
                }

                /* find a solution. */
                solve_and_save_lp(a);
            }
        }

        save_print_hero_villain_stats();
    }

    virtual void print_strategic_results() {
        ElectoralMethod:print_strategic_results();
        if (g_settings.explain_strategies_) { void;
            println("  A>W voters switch to A or B to create an A vs B runoff.");
        }
    }
}
