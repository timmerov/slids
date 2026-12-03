/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
coin flip simulation

365 coin flips.

which is more likely?
5 heads in a row
or
>=185 heads.
3 cards.
*/

import slids.string;
alias slids;

uint32 g_next = 1;

uint32 myrand() {
    g_next = g_next * 1103515245 + 12345;
    return (g_next/65536) % 32768;
}

void mysrand(uint32 seed) {
    g_next = seed;
}

int32 main() {

    println(String + "Coin Flips:");
    mysrand(97531);

    ntrials = 1_000_000;
    n_5_heads_in_a_row = 0;
    n_185_or_more_heads = 0;

    for (i : 0..ntrials) {
        num_heads = 0;
        heads_in_a_row = 0;
        for (k : 0..365) {
            heads = myrand() % 2;
            if (heads) {
                ++num_heads;
            }
            if (heads_in_a_row < 5) {
                if (heads) {
                    ++heads_in_a_row;
                } else {
                    heads_in_a_row = 0;
                }
            }
        }
        if (num_heads >= 185) {
            ++n_185_or_more_heads;
        }
        if (heads_in_a_row >= 5) {
            ++n_5_heads_in_a_row;
        }
    }

    prob5 = (float=n_5_heads_in_a_row) / (float=ntrials);
    prob185 = (float=n_185_or_more_heads) / (float=ntrials);
    println(String + "ntrials=" + ntrials + " 5-in-row=" + prob5 + " 185-or-more=" + prob185);

    return 0;
}
