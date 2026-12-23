/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
star electoral method.
*/

import slids.algorithm;
import slids.dump;
import slids.math;
import slids.map;
import slids.string;
import slids.vector;
import star;
import method;
import runner;
import settings;
alias slids;

/* blocs by scores instead of rankings. */
alias ScoreMap = Map<Scores, int>;
MapNode<Key=Scores, Value=int>(
    alias scores_ = key_,
    alias size_ = value_
) {
}

/*
find the star winner.
assign a score from 0 to 5 based on utilities for each block.
*/
ElectoralMethod : StarMethod() {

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
    }

    /*
    strategic minions vote one of these strategies:
    A5 B4 usually.
    A5 B5 if B is struggling to make the run-off.
    B5 A5 is the same as A5 B5.
    B5 A4 is never better than A5 B5.

    split the blocs into two categories:
    W rank > A rank always honest.
    A rank > W rank minions. honest or strategic.

    minion pool = sum honest + a5.
    leaving an honest ballot removes its runoff vote:
    honest A>B scores lose an A vote.
    honest B>A scores lose a B vote.
    a5b4 adds an A vote.
    */
    virtual void strategic_voting() {
        /*
        W is the honest winner.
        A is the villain if a majority prefer W>A.
        A is the hero if a majority prefer A>W.
        B is the cohort.
        A must beat B in the runoff.

        the pool of minions prefer A>W.
        some minions are honest the rest are strategic.
        strategic minions vote A5,B4 or A5,B5.
        if A loses the runoff the strategy fails and W wins.
        so minions who prefer B>A also support A.
        */

        ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;

        LP lp;
        Vector<LP:Expr> rating_exprs;
        rating_exprs.reserve(ncandidates);
        Vector<LP:Expr> constraints;
        BlocMapIters wa_blocs;
        BlocMapIters aw_blocs;
        Scores scores;
        scores.resize(ncandidates);
        ScoreMap aw_score_map;

        /* convert utilities to scores. */
        set_scores(5);

        /* sort scores by candidate instead of by ranking. */
        void sort_scores_by_candidate(
            BlocMapIter it
        ) {
            for (i : 0..g_settings.ncandidates_) {
                which = it^.rankings_[i];
                scores[which] = it^.bloc_.scores_[i];
            }
        }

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
            //dump(#a);

            /*
            if A beats W (the winner) then strategically voting
            to make A the winner is good strategic voting.
            otherwise it's bad strategic voting.
            */
            a_beats_w = g_runner.pairwise_.is_winner(a, winner_);

            /*
            we need an an AB runoff.
            we need to find B who loses to A in the runoff.
            B can be W.
            the runoff is decided by scores, not rankings.
            the LP decides if A beats B in the runoff.
            */
            for (b : 0..ncandidates) {
                /* B cannot be A. */
                if (b == a) {
                    continue;
                }
                //dump(#b);
                //lp.verbose_ = (a == 1 && b == 2);
                //lp.debug_ = (a == 0 && b == 1);

                /*
                ==tsc==
                claude also insists that the cost is pool - honest minions.
                instead of strategic minions.
                not sure how to implement that.
                */

                /*
                get raw votes for A and B.
                we sometimes add votes to A.
                we never remove votes from B.
                we can't reject cases where B has more votes than A.
                */
                avotes = 0;
                bvotes = 0;
                for (it : bloc_map^) {
                    sort_scores_by_candidate(it);
                    ascore = scores[a];
                    bscore = scores[b];
                    if (ascore > bscore) {
                        avotes += it^.bloc_.size_;
                    } else if (bscore > ascore) {
                        bvotes += it^.bloc_.size_;
                    }
                }

                /* reset things. */
                rating_exprs.clear();
                rating_exprs.resize(ncandidates);
                constraints.clear();
                wa_blocs.clear();
                aw_blocs.clear();

                /* separate blocs that prefer: W>A and A>W. */
                for (it : bloc_map^) {
                    for (which : it^.rankings_) {
                        if (which == winner_) {
                            wa_blocs.append(it);
                            break;
                        }
                        if (which == a) {
                            aw_blocs.append(it);
                            break;
                        }
                    }
                }

                /* combine aw_blocs. */
                aw_score_map.clear();
                for (it : aw_blocs) {
                    sort_scores_by_candidate(it);
                    found_it = aw_score_map.find(scores);
                    if (found_it == aw_score_map.end()) {
                        aw_score_map.insert(scores, it^.bloc_.size_);
                    } else {
                        found_it^.value_ += it^.bloc_.size_;
                    }
                }

                /* begin linear programming. */
                lp.reset();

                /* count ratings from W>A voters. */
                for (it : wa_blocs) {
                    for (i : 0..ncandidates) {
                        score = it^.bloc_.scores_[i];
                        c = it^.rankings_[i];
                        rating_exprs[c] += it^.bloc_.size_ * score;
                    }
                }

                /* runoff vote count expressions for A and B. */
                LP:Expr avotes_expr = avotes;
                LP:Expr bvotes_expr = bvotes;

                /* honest minions. */
                LP:Expr pool;
                for (it : aw_score_map) {
                    /* honest minions are not-costly. */
                    name = String + "h";
                    for (score : it^.scores_) {
                        name += score;
                    }
                    var = lp.add_var(name, false);
                    var_expr LP:Expr = var;

                    /* count ratings from honest minions. */
                    for (i : 0..ncandidates) {
                        score = it^.scores_[i];
                        if (score != 0) {
                            rating_exprs[i] += var_expr * score;
                        }
                    }

                    /* honest minions are limited. */
                    row = constraints.append();
                    row^ = LP:Expr + var + LP:lte + it^.size_;

                    /* replace the fixed runoff count with the honest minions. */
                    ascore = it^.scores_[a];
                    bscore = it^.scores_[b];
                    if (ascore > bscore) {
                        avotes_expr -= it^.size_;
                        avotes_expr += var_expr;
                    } else if (bscore > ascore) {
                        bvotes_expr -= it^.size_;
                        bvotes_expr += var_expr;
                    }

                    /* add the bloc size to the pool. */
                    pool += it^.size_;

                    /* remove honest minions from the pool. */
                    pool -= var;
                }

                /* strategic minions are the only costly variable. */
                a5_var = lp.get_cost_var();
                a5_expr LP:Expr = a5_var;

                /* some of the strategic minions vote A over B. */
                a5b4_var = lp.add_var("A5B4", false);
                a5b4_expr LP:Expr = a5b4_var;

                /* remove strategic minions from the pool. */
                pool -= a5_var;

                /* a5b4 voters must be less than strategic voters. */
                row = a5_expr + LP:gte + a5b4_expr;
                lp.add_row(row);

                /* count ratings for strategic minions. */
                rating_exprs[a] += a5_expr * 5;
                rating_exprs[b] += a5_expr * 5 - a5b4_expr;

                /* add strategic votes to A's count. */
                avotes_expr += a5b4_expr;

                /* A's votes must beat B's. */
                row = avotes_expr + gt_or_gte(a,b) + bvotes_expr;
                lp.add_row(row);

                /* add the honest minion bloc size constraints. */
                for (row : constraints) {
                    lp.add_row(row^);
                }

                /* add the pool size constraint. */
                row = pool + LP:eq + 0;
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

                /*
                find a solution.
                this problem is somewhat notorious for being difficult for the
                linear programming solver to solve.
                so we'll use the slower (possibly) safer experimental method.
                */
                if (a_beats_w) {
                    lp.solve_experimental(min_angels);
                } else {
                    lp.solve_experimental(min_minions);
                }
                /*
                lp.solve();
                if (a_beats_w) {
                    lp.solve_integral(min_angels);
                } else {
                    lp.solve_integral(min_minions);
                }
                */

                /* every solution is better. save it. */
                if (lp.get_state() == kSolvedIntegral) {
                    if (a_beats_w) {
                        hero = a;
                        herob = b;
                        min_angels = lp.get_minimum();
                        //dump(#min_angels);
                    } else {
                        villain = a;
                        villainb = b;
                        min_minions = lp.get_minimum();
                        //dump(#min_minions);
                    }
                }
            }
        }

        /* save stats for villains. */
        if (villain >= 0) {
            namev = candidates^[villain].name_;
            nameb = candidates^[villainb].name_;
            println(String + " " + name_ + " (worse): " + namev + " needs " + min_minions
                + " voters to create a " + namev + " vs " + nameb + " runoff.");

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
                + " voters to create a " + nameh + " vs " + nameb + " runoff.");

            ++nheroes_;
            nangels_ += min_angels;
        }
    }

    virtual void print_strategic_results() {
        ElectoralMethod:print_strategic_results();
        if (g_settings.explain_strategies_) { void;
            println("  A>W voters switch to A5B5 or A5B4.");
        }
    }
}
