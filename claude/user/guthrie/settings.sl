/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
configuration settings.
*/

import slids.string;
import settings;
alias slids;

stdc import {
    void exit(int status);
    int32 strtol(const char[] str, (const char[])^ endptr, int32 len);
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
        /* number of candidates */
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
        intutition says 0.4 would be reasonable.
        this means most real world issues are reasonably correlated.
        and/or the minor issues are less important than the major one.
        which seems to be the case.
        1.0 means we have many uncorrelated issues.
        and they are all equally important.
        which seems a bit of a stretch.
        */
        axis_weight_decay_ = 0.4;
        //axis_weight_decay_ = 1.0;

        /* options for choosing candidates */
        candidate_method_ = kCandidatesSingleTransferableVote;

        /*
        with the single transferable vote primary...
        we choose a number of voters to be candidates.
        intutition says the number should be between the cube root (0.333)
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
                    option = option.slice(0, k);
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
    }

    void set_value(
        String^ option,
        String^ value
    ) {
        if (option^ == "ntrials") {
            ntrials_ = value^.to_int();
            return;
        }

        /* error */
        print_usage();
        stdc:exit(1);
    }
}

String() {
    int to_int() {
        str = c_str();
        const char[] endptr = nullptr;
        value int = stdc:strtol(str, ^endptr, 10);
        /* ==tsc== should really check for errors here. */
        return value;
    }
}
