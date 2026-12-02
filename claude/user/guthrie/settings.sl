/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
configuration settings.
*/

import slids.string;
import random;
import runner;
import settings;
alias slids;

stdc import {
    void exit(int status);
}

global Settings g_settings;

Settings() {
    _() {
        /* number of trials. */
        ntrials_ = 1;
        //ntrials_ = 10;
        //ntrials_ = 30;
        //ntrials_ = 100;
        //ntrials_ = 300;
        //ntrials_ = 1000;
        //ntrials_ = 3*1000;
        //ntrials_ = 10*1000;
        //ntrials_ = 30*1000;

        /* number of voters. */
        //nvoters_ = 20;
        //nvoters_ = 50;
        //nvoters_ = 100;
        nvoters_ = 1000;
        //nvoters_ = 3*1000;
        //nvoters_ = 10*1000;

        /*
        ==tsc==
        most of the settings are read-only.
        this one is the exception.
        it's changed by TestRunner:check_independence().
        meh.
        */
        /* number of candidates. */
        //ncandidates_ = 3;
        //ncandidates_ = 4;
        ncandidates_ = 5;
        //ncandidates_ = 6;
        //ncandidates_ = 7;
        //ncandidates_ = 9;

        /* options for distributing the electorate. */
        //electorate_method_ = kElectorateUniform;
        //electorate_method_ = kElectorateRandom;
        electorate_method_ = kElectorateClusters;

        /* options for clustered method. */
        nclusters_ = ncandidates_ * 2;

        /* options for number of issue dimensions (axes). */
        //naxes_ = 1;
        naxes_ = 2;
        //naxes_ = 3;

        /*
        option for relative weighting of the axes.
        the major axis has a weight of 1.0.
        successive axes are scaled by this factor.
        should be >0.0 and <=1.0.
        intuition says 0.4 would be reasonable.
        this means most real world issues are reasonably correlated.
        and/or the minor issues are less important than the major one.
        which seems to be the case.
        1.0 means we have many uncorrelated issues.
        and they are all equally important.
        which seems a bit of a stretch.
        */
        axis_weight_decay_ = 0.4;
        //axis_weight_decay_ = 1.0;

        /* options for choosing candidates. */
        candidate_method_ = kCandidatesSingleTransferableVote;

        /*
        with the single transferable vote primary...
        we choose a number of voters to be candidates.
        intuition says the number should be between the cube root (0.333)
        and the square root (0.5) of the number of voters.
        too few is not a representative statistical distribution of the voters.
        too many takes too long and doesn't help.
        might even hurt.
        default compromise is about 0.4.
        */
        primary_power_ = 0.4;

        /*
        the assumption is voters are more radical than candidates.
        we select candidates at random from the voters.
        then we move them towards the middle.
        a dispersion factor of 1.00 means don't move them at all.
        0.00 means move them to the exact center.
        real world estimates for dispersion range from 0.3 to 0.9.
        with best guess around 0.7.
        low dispersion amplifies errors by the electoral method.
        with dispersion around 0.7, plurality satisfaction is 0.0 or negative.
        interesting.
        */
        //dispersion_ = 1.0;
        dispersion_ = 0.7;
        //dispersion_ = 0.3;

        /* option to use a fixed seed for testing. */
        seed_choice_ = 0;
        //seed_choice_ = 1795845576090869032;

        /*
        option to use approval votes to find guthrie winner.
        this seems like it should work well.
        but it actually increases the opportunities for strategic voting
        that lowers total voter satisfaction.
        this is not recommended.
        */
        use_approval_votes_ = false;
        //use_approval_votes_ = true;

        /*
        option to find the theoretical best candidate from the voters.
        this feature is expensive and not used by the art.
        */
        //find_theoretical_best_candidate_ = true;
        find_theoretical_best_candidate_ = false;

        /*
        option to use the median voter and a constructed average voter
        for calculating voter satisfaction.
        this is not recommended.
        */
        //use_median_for_satisfaction_ = true;
        use_median_for_satisfaction_ = false;

        /*
        option to show the electorate distribution.
        this is a bit spammy.
        */
        //show_electorate_distribution_ = true;
        show_electorate_distribution_ = false;

        /*
        option to show the voter blocs.
        this is a bit spammy.
        */
        show_voter_blocs_ = true;
        //show_voter_blocs_ = false;

        /*
        option to show details of all coombs rounds.
        this is a bit spammy.
        */
        //show_coombs_rounds_ = true;
        show_coombs_rounds_ = false;

        /*
        option to explain voter strategies for each method
        in the summary.
        */
        //explain_strategies_ = false;
        explain_strategies_ = true;

        /* some functions should sometimes be quiet. */
        quiet_ = true;
    }

    ~() {
    }

    /*
    usage:
    guthrie [option value]...
    guthrie [option=value]...
    examples:
    guthrie ntrials=3 nvoters 1000 show_voter_blocs true
    help:
    guthrie help | --help | h | -h | ? | -?
    list all options:
    guthrie help full | long | all | options

    no spaces around the equals sign =.
    must match name of field exactly.
    no trailing underscore _.
    bool's accept "true" and "false" as well as 0 not-0.
    all options have arguments or error.
    print usage and exit on a parse error.
    */
    void parse_command_line(
        int32 argc,
        (const char[])[] argv
    ) {
        for (i : 1..argc) {
            /* get the option and its value. */
            String option = argv[i];
            String value;
            for (k : 1..option.size()) {
                if (option[k] == '=') {
                    value = option.slice(k+1);
                    option.truncate(k);
                    break;
                }
            }
            if (value.empty()) {
                ++i;
                if (i >= argc) {
                    print_usage();
                    stdc:exit(1);
                }
                value = argv[i];
            }

            /* help is the only option with an optional value. */
            check_help(option, value);

            /* all other options require a value. */
            if (value.empty()) {
                print_usage();
                stdc:exit(1);
            }

            /* set the value of the option. */
            set_value(option, value);
        }
    }

    void check_help(
        String^ option,
        String^ value
    ) {
        if (option^ == "help"
        ||  option^ == "--help"
        ||  option^ == "h"
        ||  option^ == "-h"
        ||  option^ == "?"
        ||  option^ == "-?"
        ) {
            if (value^ == "full"
            ||  value^ == "long"
            ||  value^ == "all"
            ||  value^ == "options"
            ) {
                print_options();
                stdc:exit(0);
            }
            /* error. */
            print_usage();
            stdc:exit(0);
        }
    }

    void print_usage() {
        println("Usage:");
        println("  guthrie [option value]...");
        println("  guthrie [option=value]...");
        println("Example:");
        println("  guthrie ntrials=3 nvoters 1000 show_voter_blocs true");
        println("Help:");
        println("  guthrie help | --help | h | -h | ? | -?");
        println("list all options:");
        println("  guthrie help full | long | all | options.");
    }

    void print_options() {
        println("Options:");
        println(String + "  ntrials (int=" + ntrials_ + "): number of trials.");
        println(String + "  nvoters (int=" + nvoters_ + "): number of voters.");
        println(String + "  ncandidates (int=" + ncandidates_ + "): number of candidates.");
        String electorate_name;
        switch (electorate_method_) {
            kElectorateUniform: { electorate_name = "uniform"; }
            kElectorateRandom: { electorate_name = "random"; }
            kElectorateClusters: { electorate_name = "clusters"; }
        }
        println(String + "  electorate_method (enum=" + electorate_name + "): options for distributing the electorate.");
        println("    uniform | random | clusters");
        println(String + "  nclusters (int=" + nclusters_ + "): options for clustered method.");
        println(String + "  naxes (int=" + naxes_ + "): options for number of issue dimensions (axes).");
        println(String + "  axis_weight_decay (float=" + axis_weight_decay_ + "):");
        println("    option for relative weighting of the axes.");
        println("    the major axis has a weight of 1.0.");
        println("    successive axes are scaled by this factor.");
        println("    should be >0.0 and <=1.0.");
        println("    intuition says 0.4 would be reasonable.");
        println("    this means most real world issues are reasonably correlated.");
        println("    and/or the minor issues are less important than the major one.");
        println("    which seems to be the case.");
        println("    1.0 means we have many uncorrelated issues.");
        println("    and they are all equally important.");
        println("    which seems a bit of a stretch.");
        candidate_name = to_string(candidate_method_);
        println(String + "  candidate_method (enum=" + candidate_name + "): options for choosing candidates.");
        println("    random | single_transferable_vote");
        println(String + "  primary_power (float=" + primary_power_ + "):");
        println("    with the single transferable vote primary...");
        println("    we choose a number of voters to be candidates.");
        println("    intuition says the number should be between the cube root (0.333)");
        println("    and the square root (0.5) of the number of voters.");
        println("    too few is not a representative statistical distribution of the voters.");
        println("    too many takes too long and doesn't help.");
        println("    might even hurt.");
        println("    default compromise is about 0.4.");
        println(String + "  dispersion (float=" + dispersion_ + "):");
        println("    the assumption is voters are more radical than candidates.");
        println("    we select candidates at random from the voters.");
        println("    then we move them towards the middle.");
        println("    a dispersion factor of 1.00 means don't move them at all.");
        println("    0.00 means move them to the exact center.");
        println("    real world estimates for dispersion range from 0.3 to 0.9.");
        println("    with best guess around 0.7.");
        println("    low dispersion amplifies errors by the electoral method.");
        println("    with dispersion around 0.7, plurality satisfaction is 0.0 or negative.");
        println("    interesting.");
        println(String + "  seed_choice (uint64=" + seed_choice_ + "): option to use a fixed seed for testing.");
        println(String + "  use_approval_votes (bool=" + use_approval_votes_ + "):");
        println("    option to use approval votes to find guthrie winner.");
        println("    this seems like it should work well.");
        println("    but it actually increases the opportunities for strategic voting");
        println("    that lowers total voter satisfaction.");
        println("    this is not recommended.");
        println(String + "  find_theoretical_best_candidate (bool=" + find_theoretical_best_candidate_ + "):");
        println("    option to find the theoretical best candidate from the voters.");
        println("    this feature is expensive and not used by the art.");
        println(String + "  use_median_for_satisfaction (bool=" + use_median_for_satisfaction_ + "):");
        println("    option to use the median voter and a constructed average voter");
        println("    for calculating voter satisfaction.");
        println("    this is not recommended.");
        println(String + "  show_electorate_distribution (bool=" + show_electorate_distribution_ + "):");
        println("    option to show the electorate distribution.");
        println("    this is a bit spammy.");
        println(String + "  show_voter_blocs (bool=" + show_voter_blocs_ + "):");
        println("    option to show the voter blocs.");
        println("    this is a bit spammy.");
        println(String + "  show_coombs_rounds (bool=" + show_coombs_rounds_ + "):");
        println("    option to show details of all coombs rounds.");
        println("    this is a bit spammy.");
        println(String + "  explain_strategies (bool=" + explain_strategies_ + "):");
        println("    option to explain voter strategies for each method");
        println("    in the summary.");
        println(String + "  quiet (bool=" + quiet_ + "): some functions should sometimes be quiet.");
    }

    String to_string(
        CandidateSelectionMethod candidate_method
    ) {
        switch (candidate_method_) {
            kCandidatesRandom: {
                return "random";
            }
            kCandidatesSingleTransferableVote: {
                return "single_transferable_vote";
            }
        }
        return "<error>";
    }

    void set_value(
        String^ option,
        String^ value
    ) {
        if (option^ == "ntrials") {
            ntrials_ = value^.to_int();
            return;
        }
        if (option^ == "nvoters") {
            nvoters_ = value^.to_int();
            return;
        }
        if (option^ == "ncandidates") {
            ncandidates_ = value^.to_int();
            return;
        }
        if (option^ == "electorate_method") {
            if (value^ == "uniform") {
                electorate_method_ = kElectorateUniform;
                return;
            }
            if (value^ == "random") {
                electorate_method_ = kElectorateRandom;
                return;
            }
            if (value^ == "clusters") {
                electorate_method_ = kElectorateClusters;
                return;
            }
            /* unknown value falls through to the error. */
        }
        if (option^ == "nclusters") {
            nclusters_ = value^.to_int();
            return;
        }
        if (option^ == "naxes") {
            naxes_ = value^.to_int();
            return;
        }
        if (option^ == "axis_weight_decay") {
            axis_weight_decay_ = value^.to_float();
            return;
        }
        if (option^ == "candidate_method") {
            if (value^ == "random") {
                candidate_method_ = kCandidatesRandom;
                return;
            }
            if (value^ == "single_transferable_vote") {
                candidate_method_ = kCandidatesSingleTransferableVote;
                return;
            }
            /* unknown value falls through to the error. */
        }
        if (option^ == "primary_power") {
            primary_power_ = value^.to_float();
            return;
        }
        if (option^ == "dispersion") {
            dispersion_ = value^.to_float();
            return;
        }
        if (option^ == "seed_choice") {
            seed_choice_ = value^.to_uint64();
            return;
        }
        if (option^ == "use_approval_votes") {
            use_approval_votes_ = value^.to_bool();
            return;
        }
        if (option^ == "find_theoretical_best_candidate") {
            find_theoretical_best_candidate_ = value^.to_bool();
            return;
        }
        if (option^ == "use_median_for_satisfaction") {
            use_median_for_satisfaction_ = value^.to_bool();
            return;
        }
        if (option^ == "show_electorate_distribution") {
            show_electorate_distribution_ = value^.to_bool();
            return;
        }
        if (option^ == "show_voter_blocs") {
            show_voter_blocs_ = value^.to_bool();
            return;
        }
        if (option^ == "show_coombs_rounds") {
            show_coombs_rounds_ = value^.to_bool();
            return;
        }
        if (option^ == "explain_strategies") {
            explain_strategies_ = value^.to_bool();
            return;
        }
        if (option^ == "quiet") {
            quiet_ = value^.to_bool();
            return;
        }

        /* error */
        print_usage();
        stdc:exit(1);
    }

    /* show configuration. */
    void print() {
        seed = rng:get_seed();

        println(String + "Configuration:");
        println(String + " Number trials    : " + ntrials_);
        println(String + " Number voters    : " + nvoters_);
        println(String + " Number candidates: " + ncandidates_);
        if (seed_choice_ == 0) {
            println(String + " Random seed      : " + seed);
        } else {
            println(String + " Fixed seed       : " + seed);
        }
        switch (electorate_method_) {
            kElectorateUniform: {
                println(String + " Electorate       : uniform");
            } kElectorateRandom: {
                println(String + " Electorate       : random");
            } kElectorateClusters: {
                println(String + " Electorate       : clusters (" + nclusters_ + ")");
            }
        }
        if (naxes_ == 1) {
            println(String + " Issue axes       : " + naxes_);
        } else {
            println(String + " Issue axes       : " + naxes_ + " (" + axis_weight_decay_ + ")");
        }
        println(String + " Dispersion       : " + dispersion_);

        if (use_approval_votes_) {
            println(String + " Note: Guthrie winner is found using approval votes instead of single vote.");
        }

        if (use_median_for_satisfaction_) {
            println(String + " Note: non-standard satisfaction metric is being shown.");
            println(String + "  The best utility is estimated by the median voter.");
            println(String + "  The worst utility is estimated by one of the extreme voters.");
            println(String + "  The average utility is 90% best and 10% worst.");
        }

        println("  - - - - - - - - - - - - - - - - - - - - - - - -");
        println(String + " candidate_method                : " + to_string(candidate_method_));
        println(String + " primary_power                   : " + primary_power_);
        println(String + " use_approval_votes              : " + use_approval_votes_);
        println(String + " find_theoretical_best_candidate : " + find_theoretical_best_candidate_);
        println(String + " use_median_for_satisfaction     : " + use_median_for_satisfaction_);
        println(String + " show_electorate_distribution    : " + show_electorate_distribution_);
        println(String + " show_voter_blocs                : " + show_voter_blocs_);
        println(String + " show_coombs_rounds              : " + show_coombs_rounds_);
        println(String + " explain_strategies              : " + explain_strategies_);
        println(String + " quiet                           : " + quiet_);
    }
}
