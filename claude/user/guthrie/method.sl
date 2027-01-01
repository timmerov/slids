/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
electoral method base class.
*/

import slids.algorithm;
import slids.math;
import slids.string;
import method;
import runner;
import settings;
alias slids;

/*
base class for electoral methods.
every derived class must define find_winner.
*/
ElectoralMethod() {

    global int g_nmethods = 0;

    _() {
        ++g_nmethods;
    }
    virtual ~() {}

    /* find winner with default parameter. */
    void find_winner() {
        find_winner(g_settings.quiet_);
    }

    /* pretty print the winner. */
    virtual void print_winner() {
        Format fmt;
        fmt.min_width_ = kWidth;
        str = String + " " + name_;
        result = result_to_string(g_runner.guthrie_.winner_, winner_);
        winner_name = g_runner.candidates_[winner_].name_;
        println(String + fmt*str + ": " + winner_name + " " + result);
    }

    /* calculate and correlation. */
    void calculate_results(
    ) {
        /* calculate satisfaction. */
        ntrials float64 = g_settings.ntrials_;
        float64 average_utility = total_utility_ / ntrials;
        satisfaction_ = calculate_satisfaction(average_utility, g_runner.accumulated_);
    }

    /* pretty print satisfaction. */
    virtual void print_satisfaction() {
        Format fmt;
        fmt.min_width_ = kWidth;
        str = String + " " + name_;
        println(String + fmt*str + ": " + satisfaction_);
    }

    /* analyze strategic voting. */
    virtual void strategic_voting() {
        /* do nothing. */
    }

    /* pretty print strategic voting summary. */
    virtual void print_strategic_results() {
        Format fmt;
        fmt.float_style_ = kFixedPoint;
        fmt.precision_ = 1;

        println(String + " " + name_ + ":");

        ntrials float64 = g_settings.ntrials_;
        nvoters float64 = g_settings.nvoters_;
        nvillains float64 = nvillains_;
        wins = 100.0 * nvillains / ntrials;
        println(String + "  worse outcome: " + fmt*wins + "% (" + nvillains_ + "/" + g_settings.ntrials_ + ")");

        if (nvillains_ > 0) {
            coalition_size = nminions_ / nvillains;
            coalition_pct = 100.0 * coalition_size / nvoters;
            println(String + "   strategic voters: " + fmt*coalition_pct + "% ("
                + fmt*coalition_size + "/" + g_settings.nvoters_ + ")");

            nupsets float64 = ncondorcet_upsets_;
            upset_pct = 100.0 * nupsets / nvillains;
            println(String + "   condorcet upset: " + fmt*upset_pct + "% ("
                + ncondorcet_upsets_ + "/" + nvillains_ + ")");

            condorcet_idx = g_runner.condorcet_.idx_;
            ncws = g_runner.correlation_.count(idx_, condorcet_idx);
            String cw_upset_str;
            if (ncws) {
                cw_upset_pct = 100.0 * nupsets / (float64=ncws);
                println(String + "   condorcet vulnerability: " + fmt*cw_upset_pct + "% ("
                    + nupsets + "/" + ncws + ")");
            }
        }

        nheroes float64 = nheroes_;
        wins = 100.0 * nheroes / ntrials;
        println(String + "  better outcome: " + fmt*wins + "% (" + nheroes_ + "/" + g_settings.ntrials_ + ")");

        if (nheroes_ > 0) {
            coalition_size = nangels_ / nheroes;
            coalition_pct = 100.0 * coalition_size / nvoters;
            println(String + "   strategic voters: " + fmt*coalition_pct + "% ("
                + fmt*coalition_size + "/" + g_settings.nvoters_ + ")");
        }
    }

    /* reset hero and villain data. */
    void reset_hero_villain() {
        hero_ = -1;
        min_angels_ = -1;
        villain_ = -1;
        min_minions_ = -1;
    }

    /* solve the linear programming model. */
    void solve_lp() {
        if (is_hero_) {
            lp_.solve(min_angels_);
        } else {
            lp_.solve(min_minions_);
        }

        if (g_settings.exact_minion_counts_) {
            if (lp_.get_state() == kSolvedFractional) {
                if (is_hero_) {
                    lp_.solve_integral(min_angels_);
                } else {
                    lp_.solve_integral(min_minions_);
                }
            }
        }
    }

    /*
    solve the linear programming model.
    and save the results for the hero or villain.
    */
    void solve_and_save_lp(
        int winner
    ) {
        solve_lp();
        if (lp_.is_solved()) {
            helpers = lp_.get_minimum();
            if (is_hero_) {
                if (hero_ < 0 || min_angels_ > helpers) {
                    hero_ = winner;
                    min_angels_ = helpers;
                }
            } else {
                if (villain_ < 0 || min_minions_ > helpers) {
                    villain_ = winner;
                    min_minions_ = helpers;
                }
            }
        }
    }

    /* save and print stats for heros and villains. */
    void save_print_hero_villain_stats() {
        candidates = ^g_runner.candidates_;

        /* save stats for villains. */
        if (villain_ >= 0) {
            namev = candidates^[villain_].name_;
            println(String + " " + name_ + " (worse): " + namev + " needs " + min_minions_
                + " strategic voters.");

            ++nvillains_;
            nminions_ += min_minions_;

            cw = g_runner.condorcet_.winner_;
            if (cw >= 0 && cw == winner_) {
                ++ncondorcet_upsets_;
            }
        }

        /* save stats for heroes. */
        if (hero_ >= 0) {
            nameh = candidates^[hero_].name_;
            println(String + " " + name_ + " (better): " + nameh + " needs " + min_angels_
                + " strategic voters.");

            ++nheroes_;
            nangels_ += min_angels_;
        }
    }
}

/* if winner is expected then "pass" otherwise "=FAIL=" or "n/a". */
(const char)[] result_to_string(int winner, int expected) {
    if (expected < 0) {
        return "n/a";
    }
    if (winner == expected) {
        return "pass";
    }
    return "=FAIL=";
}

/* calculate satisfaction from utility and metrics. */
float64 calculate_satisfaction(
    float64 utility,
    SatisfactionMetrics^ metric
) {
    float64 best = metric^.best_;
    float64 average = metric^.average_;
    float64 satisfaction = (utility - average) / (best - average);
    return satisfaction;
}

/*
utility method to return the margin of victory.
this is the number of votes A can surrender and still beat B.
*/
int victory_margin(
    int a,
    int b,
    int votesa,
    int votesb
) {
    margin = votesa - votesb;

    /* apply the tie-breaker rule. */
    if (a > b) {
        --margin;
    }

    return margin;
}

/*
utility method to return the margin of loss.
this is the number of votes A can gain and still lose to B.
*/
int loss_margin(
    int a,
    int b,
    int votesa,
    int votesb
) {
    margin = votesb - votesa;

    /* apply the tie-breaker rule. */
    if (a < b) {
        --margin;
    }

    return margin;
}

/*
cycle through all possible permutations.
assume it starts in ascending order.
*/
bool permute(Vector<int>^ order, int n = -1) {
    if (n < 0) {
        n = (int=order^.size());
    }
    for (i : (n-2)..>=0) {
        if (order^[i] < order^[i+1]) {
            for (k : (n-1)..>i) {
                if (order^[k] > order^[i]) {
                    order^[k] <--> order^[i];
                    for (p=i+1, q=n-1) (p < q) {++p; --q;} {
                        order^[p] <--> order^[q];
                    }
                    return false;
                }
            }
        }
    }
    return true;
}

/*
convert rankings to voting schedule given an elimination order.
*/
Rankings rankings_to_schedule(
    Rankings^ rankings,
    Rankings^ elimination_order
) {
    /* there may be more rankings than elimination orders. */
    nr int = rankings^.size();
    neo int = elimination_order^.size();
    Rankings schedule;
    schedule.reserve(nr);
    elligible uint = (1<<nr) - 1;
    for (i : 0..nr) {
        for (which : rankings^) {
            uint bit = 1 << which;
            if (bit & elligible) {
                schedule.append(which);
                break;
            }
        }
        if (i < neo) {
            uint bit = 1 << elimination_order^[i];
            elligible &= ~bit;
        }
    }
    return schedule;
}

/*
convert rankings to last-first voting schedule given an elimination order.
*/
Rankings rankings_to_last_first_schedule(
    Rankings^ rankings,
    Rankings^ elimination_order
) {
    /* there may be more rankings than elimination orders. */
    nr int = rankings^.size();
    neo int = elimination_order^.size();
    Rankings schedule;
    schedule.reserve(nr);
    elligible uint = (1<<nr) - 1;
    for (i : 0..nr) {
        for (k : (nr-1)..>=0) {
            which = rankings^[k];
            uint bit = 1 << which;
            if (bit & elligible) {
                schedule.append(which);
                break;
            }
        }
        if (i < neo) {
            uint bit = 1 << elimination_order^[i];
            elligible &= ~bit;
        }
    }
    return schedule;
}

/*
utility functions for breaking ties in linear programming.
*/
LP:Comparison gt_or_gte(int a, int b) {
    /*
    a wants to win this contest.
    a wins ties iff a<b.
    */
    if (a < b) {
        /* a wins ties. */
        return LP:gte.Comparison;
    }
    /* a loses ties. */
    return LP:gt.Comparison;
}

/*
utility functions for breaking losing ties in linear programming.
*/
LP:Comparison lt_or_lte(int a, int b) {
    /*
    this is used by coombs.
    the candidate with the most votes loses.

    if a votes < b votes then b loses.
    if a<b and a votes == b votes then choose b to lose.
    if a>b and a votes == b votes then choose a to lose.
    */
    if (a < b) {
        return LP:lte.Comparison;
    }
    return LP:lt.Comparison;
}

/*
set scores of every candidate in every bloc.
*/
void set_scores(int max_score) {
    ncandidates = g_settings.ncandidates_;
    bloc_map = ^g_runner.bloc_map_;

    /* for each voter bloc. */
    for (it : bloc_map^) {
        first = it^.bloc_.utilities_[0];
        last = it^.bloc_.utilities_[ncandidates-1];
        denom = first - last;
        if (denom == 0.0) {
            denom = 1.0;
        }
        /* scale from 0..max which is max + divisions. */
        scale float64 = max_score + 1;
        denom /= scale;

        for (i : 0..ncandidates) {
            utility = it^.bloc_.utilities_[i];
            rating = (utility - last) / denom;
            score int = math:floor(rating);
            score = math:clamp(score, 0, max_score);
            it^.bloc_.scores_[i] = score;
        }
    }
}
