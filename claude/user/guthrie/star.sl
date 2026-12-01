/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
star electoral method.
*/

import slids.algorithm;
import slids.string;
import slids.math;
import slids.vector;
import star;
import method;
import runner;
import settings;
alias slids;

/*
find the star winner.
assign a score from 0 to 5 based on utilities for each block.
*/
ElectoralMethod : StarMethod() {

    _() { }
    virtual ~() { }

    virtual void find_winner(
        bool quiet = kQuiet
    ) {
        ncandidates = g_runner.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;

        /* initialize rating for each candidate. */
        Vector<int> ratings;
        ratings.resize(ncandidates);
        for (i : 0..ncandidates) {
            ratings[i] = 0;
        }

        /* convert utilities to scores. */
        set_scores(5);

        /* accumulate ratings. */
        for (it : bloc_map^) {
            for (i : 0..ncandidates) {
                score = it^.bloc_.scores_[i];
                int which = it^.rankings_[i];
                ratings[which] += score * it^.bloc_.size_;
            }
        }

        /* find the largest score. */
        a = -1;
        max = -1;
        for (i : 0..ncandidates) {
            int rating = ratings[i];
            if (max < rating ) {
                a = i;
                max = rating;
            }
        }

        /* find the second largest score. */
        b = -1;
        max = -1;
        for (i : 0..ncandidates) {
            if (i == a) {
                continue;
            }
            rating = ratings[i];
            if (max < rating ) {
                b = i;
                max = rating;
            }
        }

        /* find which is scored higher most often. */
        int counta = 0;
        int countb = 0;
        for (it : bloc_map^) {
            int scorea = -1;
            int scoreb = -1;
            for (i : 0..ncandidates) {
                int which = it^.rankings_[i];
                if (which == a) {
                    scorea = it^.bloc_.scores_[i];
                } else if (which == b) {
                    scoreb = it^.bloc_.scores_[i];
                }
            }

            if (scorea > scoreb) {
                counta += it^.bloc_.size_;
            } else if (scoreb > scorea) {
                countb += it^.bloc_.size_;
            }
        }
        if (counta > countb) {
            winner_ = a;
        } else if (countb > counta) {
            winner_ = b;
        } else if (a < b) {
            winner_ = a;
        } else {
            winner_ = b;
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
    strategic minions vote one of these strategies:
    A5 B4 usually.
    A5 B5 if B is struggling to make the run-off. costs A a vote.
    A4 B5 the best a B>A minion.

    we need to split the blocs into more categories:
    W rank > A rank always honest.

    subdivide A rank > W rank and A rank > B rank minions.
    ab bloc -> a5b5 or a5b4
    ab pool = sum ab + a5b5 + a5b4
    raw margin - aXbY pool += sum aXbY + a5b4

    subdivide A rank > W rank and A rank < B rank minions.
    bXaX bloc ->    b5a5 no change.
    bXaY bloc ->    b4a5 no change.
    aXbX pool = bXaX + b5a5.
    aXbY pool = bXaY + b5a4.
    */
    virtual void strategic_voting() {
        /*
        W is the honest winner.
        A is the villain.
        B is the cohort.
        a majority prefer W>A.
        a majority prefer A>B.

        the pool of minions prefer A>W.
        some minions are honest the rest are strategic.
        A>B strategic minions vote A5,B4 or A5,B5.
        B>A strategic minions vote B5,A4
        */

        ncandidates = g_runner.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;

        Vector<LP:Expr> rating_exprs;
        rating_exprs.reserve(ncandidates);
        Vector<LP:Expr> constraints;
        BlocMapIters wa_blocs;
        BlocMapIters abw_blocs;
        BlocMapIters baw_blocs;
        Scores scores;
        scores.resize(ncandidates);

        /* convert utilities to scores. */
        set_scores(5);

        /* sort scores by candidate instead of by ranking. */
        void sort_scores_by_candidate(
            BlocMapIter it
        ) {
            for (i : 0..g_runner.ncandidates_) {
                which = it^.rankings_[i];
                scores[which] = it^.bloc_.scores_[i];
            }
        }

        /* test scores for pattern. */
        bool test_pattern(
            int a,
            int ascore,
            int b,
            int bscore
        ) {
            for (i : 0..ncandidates) {
                score = scores[i];
                if (i == a) {
                    if (score != ascore) {
                        return false;
                    }
                    continue;
                }
                if (i == b) {
                    if (score != bscore) {
                        return false;
                    }
                    continue;
                }
                if (score != 0) {
                    return false;
                }
            }
            return true;
        }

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

                /* determine A's margin of victory over B. */
                avotes = 0;
                bvotes = 0;
                for (it : bloc_map^) {
                    ascore = 0;
                    bscore = 0;
                    for (which : it^.rankings_) {
                        if (which == a) {
                            ascore = it^.bloc_.scores_[a];
                        }
                        if (which == b) {
                            bscore = it^.bloc_.scores_[b];
                        }
                    }
                    if (ascore > bscore) {
                        avotes += it^.bloc_.size_;
                    } else if (bscore > ascore) {
                        bvotes += it^.bloc_.size_;
                    }
                }
                margin = victory_margin(a, b, avotes, bvotes);

                /* we need A>B by score. */
                if (margin < 0) {
                    continue;
                }

                /* reset things. */
                rating_exprs.clear();
                rating_exprs.resize(ncandidates);
                constraints.clear();
                wa_blocs.clear();
                abw_blocs.clear();
                baw_blocs.clear();

                /* find blocs that prefer: W>A; A>W and A>B; A>W and B>A. */
                for (it : bloc_map^) {
                    for (which : it^.rankings_) {
                        if (which == winner_) {
                            wa_blocs.append(it);
                            continue bloc_loop;
                        }
                        if (which == a) {
                            break;
                        }
                    }
                    for (which : it^.rankings_) {
                        if (which == a) {
                            abw_blocs.append(it);
                            continue bloc_loop;
                        }
                        if (which == b) {
                            baw_blocs.append(it);
                            continue bloc_loop;
                        }
                    }
                } :bloc_loop;

                /* begin linear programming. */
                LP lp;

                /* count ratings from W>A voters. */
                for (it : wa_blocs) {
                    for (i : 0..ncandidates) {
                        score = it^.bloc_.scores_[i];
                        c = it^.rankings_[i];
                        rating_exprs[c] += it^.bloc_.size_ * score;
                    }
                }

                /* A>B honest minions. */
                LP:Expr a5b5_pool;
                LP:Expr a5b4_pool;
                LP:Expr ab_pool;
                for (it : abw_blocs) {
                    /* honest minions are not-costly. */
                    name = String + "h" + it^.rankings_.to_string();
                    var = lp.add_var(name, false);

                    /* count ratings from honest minions. */
                    for (i : 0..ncandidates) {
                        rating_exprs[i] += (LP:Expr=var) * scores[i];
                    }

                    /* honest minions are limited. */
                    row = constraints.append();
                    row^ = LP:Expr + var + LP:lte + it^.bloc_.size_;

                    sort_scores_by_candidate(it);
                    if (test_pattern(a, 5, b, 5)) {
                        /* add the bloc size to the pool. */
                        /* remove the honest minions from the pool. */
                        a5b5_pool += it^.bloc_.size_;
                        a5b5_pool -= var;
                    } else if (test_pattern(a, 5, b, 4)) {
                        /* add the bloc size to the pool. */
                        /* remove the honest minions from the pool. */
                        a5b4_pool += it^.bloc_.size_;
                        a5b4_pool -= var;
                    } else {
                        /* add the bloc size to the pool. */
                        /* remove the honest minions from the pool. */
                        ab_pool += it^.bloc_.size_;
                        ab_pool -= var;
                    }
                }

                /* B>A honest minions. */
                LP:Expr b5a4_pool;
                LP:Expr ba_pool;
                for (it : baw_blocs) {
                    /* honest minions are not-costly. */
                    name = String + "h" + it^.rankings_.to_string();
                    var = lp.add_var(name, false);

                    /* count ratings from honest minions. */
                    for (i : 0..ncandidates) {
                        rating_exprs[i] += (LP:Expr=var) * scores[i];
                    }

                    /* honest minions are limited. */
                    row = constraints.append();
                    row^ = LP:Expr + var + LP:lte + it^.bloc_.size_;

                    sort_scores_by_candidate(it);
                    if (test_pattern(b, 5, a, 4)) {
                        /* add the bloc size to the pool. */
                        /* remove the honest minions from the pool. */
                        b5a4_pool += it^.bloc_.size_;
                        b5a4_pool -= var;
                    } else {
                        /* add the bloc size to the pool. */
                        /* remove the honest minions from the pool. */
                        ba_pool += it^.bloc_.size_;
                        ba_pool -= var;
                    }
                }

                /* strategic minions are costly. */
                a5b5_var = lp.add_var("A5B5", true);
                a5b4_var = lp.add_var("A5B4", true);
                b5a4_var = lp.add_var("A4B5", true);

                /* remove strategic minions from the pools. */
                a5b5_pool -= a5b5_var;
                a5b4_pool -= a5b4_var;
                ab_pool -= a5b5_var;
                ab_pool -= a5b4_var;
                b5a4_pool -= b5a4_var;
                ba_pool -= b5a4_var;

                /* count ratings for strategic minions. */
                a5b5_expr = LP:Expr + a5b5_var;
                a5b4_expr = LP:Expr + a5b4_var;
                b5a4_expr = LP:Expr + b5a4_var;
                rating_exprs[a] += a5b5_expr * 5 + a5b4_expr * 5 + b5a4_expr * 4;
                rating_exprs[b] += a5b5_expr * 5 + a5b4_expr * 4 + b5a4_expr * 5;

                /* A must beat B pairwise. */
                row = LP:Expr + a5b5_var + LP:lte + margin;
                lp.add_row(row);

                /* add the honest minion bloc size constraints. */
                for (row : constraints) {
                    lp.add_row(row^);
                }

                /* add the pool size constraints. twice cause equality. */
                row = ab_pool + LP:gte + 0;
                lp.add_row(row);
                row = ab_pool + LP:lte + 0;
                lp.add_row(row);
                row = ba_pool + LP:gte + 0;
                lp.add_row(row);
                row = ba_pool + LP:lte + 0;
                lp.add_row(row);

                /* A and B must have a higher total rating than all other candidates. */
                for (c : 0..ncandidates) {
                    if (c == a) {
                        continue;
                    }
                    if (c == b) {
                        continue;
                    }
                    row = rating_exprs[a] + gt_or_gte(a,c) + rating_exprs[c];
                    lp.add_row(row);
                    row = rating_exprs[b] + gt_or_gte(b,c) + rating_exprs[c];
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
    }

    virtual void print_strategic_results() {
        ElectoralMethod:print_strategic_results();
        if (kExplainStrategies) { void;
            println("  W>A and A>B pairwise. A>W voters switch to A5B5, A5B4, B5A4.");
        }
    }
}
