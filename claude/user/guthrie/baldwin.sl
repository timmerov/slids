/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
baldwin electoral method.

==tsc== known to be very slow with 6+ candidates.
sometimes slow >20s with 5.
*/

import slids.string;
import+ slids.vector;
import baldwin;
import method;
import runner;
import settings;
alias slids;

/*
eliminate the candidate with the lowest borda count.
recalculate the borda counts.
repeat.
*/
ElectoralMethod : BaldwinMethod() {
    _() { }
    virtual ~() { }

    virtual void find_winner(
        bool quiet
    ) {
        ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;

        /*
        borda counts for each candidate.
        technically, the anti-borda counts:
        0 for first place.
        N-1 for last place.
        */
        Vector<int> counts;
        counts.reserve(ncandidates);
        counts.resize(ncandidates);

        /* track the eliminated candidates. */
        eliminated = 0;

        /* n-1 rounds. */
        for (round : 0..(ncandidates-1)) {
            /* clear counts. */
            for (p^ : counts) {
                p^ = 0;
            }

            /* for each voter bloc. */
            for (it : bloc_map^) {
                bscore = 0;
                for (i : 0..ncandidates) {
                    which = it^.rankings_[i];
                    bit = 1 << which;
                    if (eliminated & bit) {
                        continue;
                    }
                    counts[which] += bscore * it^.bloc_.size_;
                    ++bscore;
                }
            }

            /* find the highest count. */
            loser = -1;
            max = -1;
            for (c : 0..ncandidates) {
                /*
                the earlier candidate wins ties.
                the later candidate is eliminated.
                */
                count = counts[c];
                if (max <= count) {
                    loser = c;
                    max = count;
                }
            }

            /* eliminate them. */
            bit = 1 << loser;
            eliminated |= bit;
        }

        /* find the remaining candidate. */
        eligible = ~eliminated;
        winner_ = -1;
        for (c : 0..ncandidates) {
            bit = 1 << c;
            if (eligible & bit) {
                winner_ = c;
                break;
            }
        }

        /* accumulate the utility. */
        candidate = ^candidates^[winner_];
        total_utility_ += candidate^.utility_;
    }

    /*
    analyze strategic voting.

    A is the hero/villain.
    the pool of minions prefer A>W.
    try all elimination orders with A last.
    for example: first EDCBA last.
    we can't conveniently row/column the strategic minions like
    we did with borda because the counts change every round.
    every strategy ranks E last.
    but not necessarily A first.
    so we need (N-1)! strategic minions. ouchie.
    the borda counts change every round.
    */
    virtual void strategic_voting() {

        ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;

        LP lp;
        Vector<BlocMapIter> aw_blocs;
        Vector<BlocMapIter> wa_blocs;
        Rankings elimination_order;
        elimination_order.reserve(ncandidates);
        Rankings strategic_rankings;
        strategic_rankings.reserve(ncandidates);
        BlocMapIterVar(
            BlocMapIter bmit_,
            LP:Var var_
        ) { }
        Vector<BlocMapIterVar> honest_minions;
        RankingsVar(
            Rankings rankings_,
            LP:Var var_
        ) { }
        Vector<RankingsVar> strategic_minions;
        nm1_factorial = 1;
        for (i : 2..ncandidates) {
            nm1_factorial *= i;
        }
        strategic_minions.reserve(nm1_factorial);
        Vector<LP:Expr> counts;
        counts.reserve(ncandidates);

        /*
        we're looking for the minimum number of strategic
        voters it would take to replace the honest winner
        with a min/maxxing villain or hero candidate.
        */
        villain = -1;
        min_minions = -1;
        hero = -1;
        min_angels = -1;

        /* every candidate except the winner is a potential hero/villain. */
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

            /* separate A>W and W>A blocs. */
            aw_blocs.clear();
            wa_blocs.clear();
            for (it : bloc_map^) {
                for (which : it^.rankings_) {
                    if (which == a) {
                        aw_blocs.append(it);
                        break;
                    }
                    if (which == winner_) {
                        wa_blocs.append(it);
                        break;
                    }
                }
            }

            /* initialize the elimination order. */
            elimination_order.clear();
            for (c : 0..ncandidates) {
                if (c == a) {
                    continue;
                }
                elimination_order.append(c);
            }
            elimination_order.append(a);

            /* all possible elimination orders. */
            while () {
                lp.reset();

                /* create honest minion variables. */
                honest_minions.clear();
                for (it : aw_blocs) {
                    name = String + "h" + it^.rankings_.to_string();
                    minion = honest_minions.append();
                    minion^.bmit_ = it;
                    minion^.var_ = lp.add_var(name, false);
                }

                /*
                initalize the strategic ranking.
                the candidate eliminated first is always the lowest ranked.
                */
                strategic_minions.clear();
                strategic_rankings.clear();
                e = elimination_order[0];
                for (c : 0..ncandidates) {
                    if (c == e) {
                        continue;
                    }
                    strategic_rankings.append(c);
                }
                strategic_rankings.append(e);

                /* create strategic minions for all possible rankings. */
                while() {
                    name = String + "s" + strategic_rankings.to_string();
                    minion = strategic_minions.append();
                    minion^.rankings_ = strategic_rankings;
                    minion^.var_ = lp.add_var(name, true);

                    done = permute(strategic_rankings, ncandidates-1);
                    if (done) {
                        break;
                    }
                }

                /* constrain the honest minions to their bloc size. */
                for (minion : honest_minions) {
                    it = minion^.bmit_;
                    row = LP:Expr + minion^.var_ + LP:lte + it^.bloc_.size_;
                    lp.add_row(row);
                }

                /* constrain the number of minions equal to the A>W pool. */
                LP:Expr pool;
                for (minion : honest_minions) {
                    it = minion^.bmit_;
                    pool += it^.bloc_.size_;
                    pool -= minion^.var_;
                }
                for (minion : strategic_minions) {
                    pool -= minion^.var_;
                }
                row = pool + LP:eq + 0;
                lp.add_row(row);

                /* track the eliminated candidates. */
                eliminated = 0;

                /* sum the borda counts for the remaining candidates each round. */
                for (round : 0..(ncandidates-1)) {
                    /* recount every round. */
                    counts.clear();
                    counts.resize(ncandidates);
                    /* W>A voters. */
                    for (it : wa_blocs) {
                        bscore = 0;
                        for (i : 0..ncandidates) {
                            which = it^.rankings_[i];
                            bit = 1 << which;
                            if (eliminated & bit) {
                                continue;
                            }
                            if (bscore > 0) {
                                counts[which] += it^.bloc_.size_ * bscore;
                            }
                            ++bscore;
                        }
                    }

                    /* honest minions. */
                    for (minion : honest_minions) {
                        it = minion^.bmit_;
                        bscore = 0;
                        for (i : 0..ncandidates) {
                            which = it^.rankings_[i];
                            bit = 1 << which;
                            if (eliminated & bit) {
                                continue;
                            }
                            if (bscore > 0) {
                                var_expr LP:Expr = minion^.var_;
                                counts[which] += var_expr * bscore;
                            }
                            ++bscore;
                        }
                    }

                    /* strategic minions. */
                    for (minion : strategic_minions) {
                        bscore = 0;
                        for (i : 0..ncandidates) {
                            which = minion^.rankings_[i];
                            bit = 1 << which;
                            if (eliminated & bit) {
                                continue;
                            }
                            if (bscore > 0) {
                                var_expr LP:Expr = minion^.var_;
                                counts[which] += var_expr * bscore;
                            }
                            ++bscore;
                        }
                    }

                    /* eliminate the candidate. */
                    e = elimination_order[round];
                    bit = 1 << e;
                    eliminated |= bit;

                    /* the now eliminated candidate must have the highest count. */
                    for (c : 0..ncandidates) {
                        bit = 1 << c;
                        if (eliminated & bit) {
                            continue;
                        }
                        row = counts[c] + lt_or_lte(c,e) + counts[e];
                        lp.add_row(row);
                    }

                }

                /* find a solution. */
                lp.solve();
                if (a_beats_w) {
                    lp.solve_integral(min_angels);
                } else {
                    lp.solve_integral(min_minions);
                }

                /* every solution is better. save it. */
                if (lp.get_state() == kSolvedIntegral) {
                    if (a_beats_w) {
                        hero = a;
                        min_angels = lp.get_minimum();
                    } else {
                        villain = a;
                        min_minions = lp.get_minimum();
                    }
                }

                /* next elimination order. */
                done = permute(elimination_order, ncandidates-1);
                if (done) {
                    break;
                }
            }
        }

        /* save stats for villains. */
        if (villain >= 0) {
            namev = candidates^[villain].name_;
            println(String + " " + name_ + " (worse): " + namev + " needs " + min_minions
                + " strategic voters.");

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
                + " strategic voters.");

            ++nheroes_;
            nangels_ += min_angels;
        }
    }

    virtual void print_strategic_results() {
        ElectoralMethod:print_strategic_results();
        if (g_settings.explain_strategies_) { void;
            println("  A>W voters vote strategically.");
        }
    }
}
