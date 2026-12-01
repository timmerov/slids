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
        int ncandidates = g_runner.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;

        /* initialize rating for each candidate. */
        Vector<int> ratings;
        ratings.resize(ncandidates);
        for (i : 0..ncandidates) {
            ratings[i] = 0;
        }

        /* for each voter bloc. */
        for (it : bloc_map^) {
            first = it^.bloc_.utilities_[0];
            last = it^.bloc_.utilities_[ncandidates-1];
            denom = first - last;
            /* scale from 0..5 which is 6 divisions. */
            denom /= 6.0;

            for (i : 0..ncandidates) {
                float64 utility = it^.bloc_.utilities_[i];
                float64 rating = (utility - last) / denom;
                score int = math:floor(rating);
                score = math:clamp(score, 0, 5);
                int which = it^.rankings_[i];
                ratings[which] += score * it^.bloc_.size_;
            }
        }

        /* find the largest score. */
        int a = -1;
        int max = -1;
        for (i : 0..ncandidates) {
            int rating = ratings[i];
            if (max < rating ) {
                a = i;
                max = rating;
            }
        }

        /* find the second largest score. */
        int b = -1;
        max = -1;
        for (i : 0..ncandidates) {
            if (i == a) {
                continue;
            }
            int rating = ratings[i];
            if (max < rating ) {
                b = i;
                max = rating;
            }
        }

        /* find which is ranked higher most often. */
        int counta = 0;
        int countb = 0;
        for (it : bloc_map^) {
            float64 first = it^.bloc_.utilities_[0];
            float64 last = it^.bloc_.utilities_[ncandidates-1];
            float64 denom = first - last;

            int scorea = -1;
            int scoreb = -1;
            for (i : 0..ncandidates) {
                float64 utility = 0.0;
                float64 rating = 0.0;
                int which = it^.rankings_[i];
                if (which == a) {
                    utility = it^.bloc_.utilities_[i];
                    rating = (utility - last) / denom;
                    scorea = (int=math:floor(6.0 * rating));
                    scorea = (int=math:clamp(scorea, 0, 5));
                } else if (which == b) {
                    utility = it^.bloc_.utilities_[i];
                    rating = (utility - last) / denom;
                    scoreb = (int=math:floor(6.0 * rating));
                    scoreb = (int=math:clamp(scoreb, 0, 5));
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
    ==tsc==
    this needs to be cleaned up.
    we should pre-calculate scores.

    we need to split the ballots into more categories:
    W rank > A rank always honest.
    subdivide the A rank > W rank minions:
    A5 B5 minion -> A5 B4
    A5 B4 minion -> A5 B5
    A4 B5 minion always honest
    A score > B score minion -> A5 B4 or A5 B5
    A score < B score minion -> A4 B5
    A score == B score A rank > B rank minion -> A5 B4
    A score == B score A rank < B rank minion -> A4 B5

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
                    first = it^.bloc_.utilities_[0];
                    last = it^.bloc_.utilities_[ncandidates-1];
                    denom = first - last;
                    /* scale from 0..5 which is 6 divisions. */
                    denom /= 6.0;

                    autility float64 = 0.0;
                    butility float64 = 0.0;

                    for (which : it^.rankings_) {
                        if (which == a) {
                            autility = it^.bloc_.utilities_[a];
                        }
                        if (which == b) {
                            butility = it^.bloc_.utilities_[b];
                            break;
                        }
                    }

                    rating = (autility - last) / denom;
                    aquant int = math:floor(rating);
                    aquant = math:clamp(aquant, 0, 5);

                    rating = (butility - last) / denom;
                    bquant int = math:floor(rating);
                    bquant = math:clamp(bquant, 0, 5);

                    if (a > b) {
                        avotes += it^.bloc_.size_;
                    } else if (b > a) {
                        bvotes += it^.bloc_.size_;
                    }
                }
                margin = victory_margin(a, b, avotes, bvotes);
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
                    first = it^.bloc_.utilities_[0];
                    last = it^.bloc_.utilities_[ncandidates-1];
                    denom = first - last;
                    /* scale from 0..5 which is 6 divisions. */
                    denom /= 6.0;

                    for (i : 0..ncandidates) {
                        utility = it^.bloc_.utilities_[i];
                        rating = (utility - last) / denom;
                        quantized int = math:floor(rating);
                        quantized = math:clamp(quantized, 0, 5);
                        c = it^.rankings_[i];
                        rating_exprs[c] += it^.bloc_.size_ * quantized;
                    }
                }

                /* A>B honest minions. */
                LP:Expr ab_pool;
                for (it : abw_blocs) {
                    first = it^.bloc_.utilities_[0];
                    last = it^.bloc_.utilities_[ncandidates-1];
                    denom = first - last;
                    /* scale from 0..5 which is 6 divisions. */
                    denom /= 6.0;

                    /* honest minions are not-costly. */
                    name = String + "h" + it^.rankings_.to_string();
                    var = lp.add_var(name, false);

                    /* count ratings from honest minions. */
                    for (i : 0..ncandidates) {
                        utility = it^.bloc_.utilities_[i];
                        rating = (utility - last) / denom;
                        quantized int = math:floor(rating);
                        quantized = math:clamp(quantized, 0, 5);
                        c = it^.rankings_[i];
                        rating_exprs[c] += (LP:Expr=var) * quantized;
                    }

                    /* honest minions are limited. */
                    row = constraints.append();
                    row^ = LP:Expr + var + LP:lte + it^.bloc_.size_;

                    /* add the bloc size to the pool. */
                    ab_pool += it^.bloc_.size_;

                    /* remove the honest minions from the pool. */
                    ab_pool -= var;
                }

                /* B>A honest minions. */
                LP:Expr ba_pool;
                for (it : baw_blocs) {
                    first = it^.bloc_.utilities_[0];
                    last = it^.bloc_.utilities_[ncandidates-1];
                    denom = first - last;
                    /* scale from 0..5 which is 6 divisions. */
                    denom /= 6.0;

                    /* honest minions are not-costly. */
                    name = String + "h" + it^.rankings_.to_string();
                    var = lp.add_var(name, false);

                    /* count ratings from honest minions. */
                    for (i : 0..ncandidates) {
                        utility = it^.bloc_.utilities_[i];
                        rating = (utility - last) / denom;
                        quantized int = math:floor(rating);
                        quantized = math:clamp(quantized, 0, 5);
                        c = it^.rankings_[i];
                        rating_exprs[c] += (LP:Expr=var) * quantized;
                    }

                    /* honest minions are limited. */
                    row = constraints.append();
                    row^ = LP:Expr + var + LP:lte + it^.bloc_.size_;

                    /* add the bloc size to the pool. */
                    ba_pool += it^.bloc_.size_;

                    /* remove the honest minions from the pool. */
                    ba_pool -= var;
                }

                /* strategic minions are costly. */
                a5b5_var = lp.add_var("A5B5", true);
                a5b4_var = lp.add_var("A5B4", true);
                b5a4_var = lp.add_var("A4B5", true);

                /* remove strategic minions from the pools. */
                ab_pool -= a5b5_var;
                ab_pool -= a5b4_var;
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
