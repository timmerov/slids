/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
test harness for comparing guthrie voting to other methods.
*/

import slids.string;
import fileio;
import runner;
import settings;
alias slids;

int32 main(int32 argc, (const char[])[] argv) {

    /*
    g_settings.parse_command_line(argc, argv);
    g_runner.run();
    */

    File file;
    file.open("datasets/00014 - sushi/00014-00000001.soc", File:kRead);
    println(String + "is_open: " + file.is_open_);
    file.close();

    return 0;
}
