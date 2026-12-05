/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
read/write file api.
*/

import slids.string;
import fileio;

alias FILE_PTR = void^;

stdc import {
    FILE_PTR fopen(const char[] filename, const char[] mode);
    int fclose(FILE_PTR fp);
}

slids {

File(
    FILE_PTR fp_ = nullptr
) {
    _() {}
    ~() {
        close();
    }

    /* open the file. */
    bool open(String^ filename, int mode) {
        /* copy filename so we can turn it into a c string. */
        fn_str = filename^;
        fn = fn_str.c_str();

        /* close the current file. */
        close();

        /* the file must not exist. */
        if (mode & kNew) {
            fp = stdc:fopen(fn, "r");
            if (fp) {
                stdc:fclose(fp);
                return false;
            }
        }
        /* the file must exist. */
        else {
            fp = stdc:fopen(fn, "r");
            if (fp) {
                stdc:fclose(fp);
            }
            if (fp == nullptr) {
                return false;
            }
        }

        /* overwrite and new imply writing. */
        if (mode & (kNew|kOverwrite)) {
            mode &= ~kWrite;
        }

        /* overwrite implies new. */
        if (mode & kOverwrite) {
            mode &= ~kNew;
        }

        /* strip noise. */
        mode &= ~(kWrite | kNew | kOverwrite);

        (const char)[] mode_s = nullptr;
        switch (mode) {
            0: {
                /* open existing file for read. */
                mode_s = "r";
            }
            kWrite: {
                /* open existing file for read and write. */
                mode_s = "r+";
            }
            kNew: {
                /* create a new file for read and write. */
                mode_s = "w+";
            }
            kOverwrite: {
                /*
                create a new file for read and write.
                or destroy the contents of an existing file
                and open it for read and write.
                */
                mode_s = "w+";
            }
            default: {
                /* internal error. */
                return false;
            }
        }

        /* open the file. */
        fp_ = stdc:fopen(fn, mode_s);

        /* update status. */
        is_open_ = (fp_ != nullptr);

        return is_open_;
    }

    /* file size. */
    intptr const size() {
        return 0;
    }

    /* set file size. */
    void set_size(intptr nbytes) {
    }

    /* current file position. */
    intptr const tell() {
        return 0;
    }

    /* set file position. */
    void seek(intptr pos) {
    }

    /*
    read data.
    stop at end of file.
    return number of bytes read.
    */
    intptr read(mutable void ^dst, intptr nbytes) {
        return 0;
    }

    /*
    write data.
    return number of bytes written.
    */
    intptr write(void ^src, intptr nbytes) {
        return 0;
    }

    /* close the file. */
    void close() {
        if (fp_) {
            stdc:fclose(fp_);
            fp_ = nullptr;
        }
        is_open_ = false;
    }
}

} /* slids namespace */
