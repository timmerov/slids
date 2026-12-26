/*
Copyright (C) 2012-2025 tim cotter. All rights reserved.
*/

/*
manage the electorate of voters.

there are several ways to model the electorate:

1. single axis - simplest.
2. multiple axes with equal weights.
3. multiple axes where the weights decrease geometrically.

per axis:

A. uniform - distributed evenly from 0.0 to 1.0.
B. random - placed at random.
with large electorates, is indistinguishable from a uniform distribution.
C. clustered - voters are normally distributed around one of several points.
how many clusters? how much spread? to be determined.
*/

import+ slids.algorithm;
import slids.math;
import+ slids.vector;
import electorate;
import random;
import settings;
alias slids;

Position() {
    /*
    calculate the utility of the other's position.
    utility is defined to be 1.0 when distance is 0.0.
    utility decreases with distance.
    */
    float64 utility(
        Position^ other
    ) {
        /* ignore weight when there is one axis. */
        naxes int = axis_.size();
        if (naxes == 1) {
            dx = axis_[0].x_ - other^.axis_[0].x_;
            float64 utility = 1.0 - math:fabs(dx);
            return utility;
        }

        /* compute weighted distance. */
        float64 sum2 = 0.0;
        for (int i : 0..naxes) {
            float64 dx = axis_[i].x_ - other^.axis_[i].x_;
            dx *= axis_[i].weight_;
            sum2 += dx * dx;
        }
        float64 dist = math:sqrt(sum2);

        /* the simplest model for utility is 1.0 - distance. */
        float64 utility = 1.0 - dist;

        return utility;
    }

    /* format the position as a string. */
    String to_string() {
        if (^self == nullptr) {
            return "N/A";
        }

        String s;
        int naxes = (int=axis_.size());
        if (naxes == 1) {
            s = axis_[0].x_;
        } else {
            s = "{";
            for (int i : 0..naxes) {
                if (i > 0) {
                    s += ", ";
                }
                s += axis_[i].x_;
            }
            s += "}";
        }
        return s;
    }

    /*
    weights start at 1.0.
    and drop by a factor of axis_weight_decay_
    each additional axis.
    */
    void set_decayed_weights() {
        float64 factor = 1.0;
        for (axis : axis_) {
            axis^.weight_ = factor;
            factor *= g_settings.axis_weight_decay_;
        }
    }

    /*
    assign each axis a weight from 0.0 to 1.0.
    scale max to 1.0.
    */
    void choose_random_weights() {
        /* choose random weights from 0.0 to 1.0. */
        float64 max_weight = 0.0;
        for (axis : axis_) {
            weight = rng:generate_float64();
            axis^.weight_ = weight;
            max_weight = math:max(max_weight, weight);
        }

        /* scale the range. */
        for (axis : axis_) {
            axis^.weight_ /= max_weight;
        }
    }
}

Cluster(
    /* size */
    int count_ = 0,

    /* position */
    Position position_
) {
    _() {} ~() {}

    /* for sorting */
    bool const op<(Cluster^ other) {
        return (position_ < other^.position_);
    }
}
alias Clusters = Vector<Cluster>;

/* for sorting */
bool const Position:op<(Position^ other) {
    return (axis_[0].x_ < other^.axis_[0].x_);
}

/* for sorting */
bool const Voter:op<(Voter^ other) {
    return (position_ < other^.position_);
}

Electorate() {
    void init() {
        /* allocate space for the voters and candidates */
        voters_.resize(g_settings.nvoters_);

        /* allocate space for the positions. */
        size_position_axes();

        /* initialize default weights. */
        init_weights();

        /* distribute the voter by the chosen method. */
        switch (g_settings.electorate_method_) {
            default:
            kElectorateUniform: {
                ranked();
            } kElectorateRandom: {
                random();
            } kElectorateClusters: {
                clusters();
            }
        }

        /* normalize non-uniform distributions. */
        if (g_settings.electorate_method_ != kElectorateUniform) {
            normalize();
        }
    }

    /* allocate space for the voter positions. */
    void size_position_axes() {
        for (voter : voters_) {
            voter^.position_.axis_.resize(g_settings.naxes_);
        }
    }

    /* initialize default weights. */
    void init_weights() {
        for (voter : voters_) {
            voter^.position_.set_decayed_weights();
        }
    }

    /*
    evenly distribute voters from 0 to 1 along a single axis.
    this is the simplest model of the electorate.
    */
    void ranked() {
        println(String + "Electorate is uniform ranked order.");
        nvoters float64 = g_settings.nvoters_;
        float64 offset = 0.5 / nvoters;
        for (int i : 0..g_settings.nvoters_) {
            axis = ^voters_[i].position_.axis_;
            axis^[0].x_ = offset + (float64=i) / nvoters;
        }
    }

    /*
    randomly distribute voters along the axes.
    */
    void random() {
        println(String + "Electorate is random.");
        for (voter : voters_) {
            /* random position. */
            for (axis : voter^.position_.axis_) {
                axis^.x_ = rng:generate_float64();
            }

            /* every voter gets their own weights. */
            if (g_settings.axis_weight_method_ == kAxisWeightVoter) {
                voter^.position_.choose_random_weights();
            }
        }
    }

    /*
    chinese restaurant process.
    */
    void clusters() {
        println(String + "Electorate is clustered.");

        /* create empty clusters. */
        Clusters clusters;
        clusters.resize(g_settings.nclusters_);
        for (cluster : clusters) {
            cluster^.count_ = 0;
            cluster^.position_.axis_.reserve(g_settings.naxes_);
            cluster^.position_.axis_.resize(g_settings.naxes_);
            for (int i : 0..g_settings.naxes_) {
                cluster^.position_.axis_[i].x_ = rng:generate_float64();
            }
            if (g_settings.axis_weight_method_ == kAxisWeightCluster) {
                cluster^.position_.choose_random_weights();
            } else {
                cluster^.position_.set_decayed_weights();
            }
        }
        quicksort(clusters);

        for (int i : 0..g_settings.nvoters_) {
            seat_voter(clusters, i);
        }
    }

    /*
    pick a random cluster and join it.
    or create a new one.

    maybe we fix the number of clusters.
    and the first voters fill empty clusters.
    how many clusters?
    maybe 2 times number of candidates.
    */
    void seat_voter(
        Clusters^ clusters,
        int k
    ) {
        /*
        what should the standard deviation be?
        should it start small and grow with the size of the table?
        this number found by trial and error.
        */
        const float64 kStdDev = 0.07;

        /* pick a cluster. */
        int where = 0;
        nclusters int = clusters^.size();
        if (k < nclusters) {
            /* seat the first n voters in their own cluster. */
            where = k;
        } else {
            /* populare clusters attract more people. */
            int rn = rng:generate_int(k);
            for (cluster : clusters^) {
                rn -= cluster^.count_;
                if (rn < 0) {
                    break;
                }
                ++where;
            }
            if (where >= nclusters) {
                println(String + "=tsc= " + ##line + ": uh oh! where=" + where +
                    " > " + nclusters + "=" + nclusters);
            }
        }

        /* add the voter to the cluster. */
        cluster = ^clusters^[where];
        cluster^.count_ += 1;

        /*
        position the voter near the cluster.
        copy the axis weights from the cluster.
        these will either be random or decayed weights.
        */
        vpos = ^voters_[k].position_;
        cpos = ^cluster^.position_;
        for (int i : 0..g_settings.naxes_) {
            vaxis = ^vpos^.axis_[i];
            caxis = ^cpos^.axis_[i];
            float64 rn = rng:normal() * kStdDev;
            float64 position = caxis^.x_ + rn;
            vaxis^.x_ = position;
            vaxis^.weight_ = caxis^.weight_;
        }

        /* clustered voters may have random weights. */
        if (g_settings.axis_weight_method_ == kAxisWeightVoter) {
            vpos^.choose_random_weights();
        }
    }

    /*
    normalize all axes at once.
    */
    void normalize() {
        Vector<float64> middle;
        middle.resize(g_settings.naxes_);

        /*
        find the maximum range.
        and the midpoint, while we are there.
        */
        float64 max_range = 0.0;
        for (i : 0..g_settings.naxes_) {
            float64 lo = +1e99;
            float64 hi = -1e99;
            for (voter : voters_) {
                x = voter^.position_.axis_[i].x_;
                lo = math:min(lo, x);
                hi = math:max(hi, x);
            }
            middle[i] = (hi + lo) / 2.0;
            range = hi - lo;
            max_range = math:max(max_range, range);
        }

        /* scale each axis. */
        for (voter : voters_) {
            for (i : 0..g_settings.naxes_) {
                mid = middle[i];
                xp = ^voter^.position_.axis_[i].x_;
                xp^ = (xp^ - mid) / max_range + 0.5;
            }
        }

        quicksort(voters_);
    }

    /*
    show all axes.
    */
    void show_distribution() {
        println(String + "Electorate distribution:");
        for (int axis : 0..g_settings.naxes_) {
            if (g_settings.naxes_ > 1) {
                println(String + " Axis: " + axis);
            }
            show_distribution(axis);
        }
    }

    /*
    show distribution for one axis.
    */
    void show_distribution(
        int axis
    ) {
        const int kNBins = 20;
        Vector<int> bins;
        bins.resize(kNBins);
        for (int i : 0..kNBins) {
            bins[i] = 0;
        }
        for (voter : voters_) {
            float64 position = voter^.position_.axis_[axis].x_;
            i int = math:floor(position * kNBins);
            i = math:clamp(i, 0, kNBins - 1);
            ++bins[i];
        }
        nvoters float64 = voters_.size();
        for (int i : 0..kNBins) {
            float64 mx = (float64=i+1) / kNBins;
            float64 frac = 100.0 * (float64=bins[i]) / nvoters;
            println(String + "  " + mx + ": " + bins[i] + " " + frac + "%");
        }
    }
}
