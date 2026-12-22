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
    int fseek(FILE_PTR fp, int64 offset, int origin);
    intptr ftell(FILE_PTR fp);
    intptr fread(mutable void^ buffer, intptr size, intptr count, FILE_PTR fp);
    intptr fwrite(void^ buffer, intptr size, intptr count, FILE_PTR fp);
}

slids {

File(
    is_open_ = false,
    FILE_PTR fp_ = nullptr
) {
    _() {}
    ~() {
        close();
    }

    enum FileState (kMustExist, kMustNotExist, kDontCare);

    /* open existing file for read only. */
    bool open_read(String^ filename) {
        return open(filename, "r", kMustExist);
    }

    /* open existing file for read/write. */
    bool open_read_write(String^ filename) {
        return open(filename, "r+", kMustExist);
    }

    /*
    create a new file.
    the file must not exist.
    open for read/write.
    use c11 wx+ mode to avoid race condition.
    */
    bool open_create(String^ filename) {
        return open(filename, "wx+", kDontCare);
    }

    /*
    overwrite an existing file - destroying its contents.
    otherwise create a new file.
    open for read/write.
    */
    bool open_overwrite(String^ filename) {
        return open(filename, "w+", kDontCare);
    }

    /* return true if the file is open. */
    bool const is_open() {
        return is_open_;
    }

    /* file size. */
    intptr const size() {
        if (is_open_ == false) {
            return -1;
        }
        pos = tell();
        stdc:fseek(fp_, 0, 2);
        file_size = tell();
        seek(pos);
        return file_size;
    }

    /* current file position. */
    intptr const tell() {
        if (is_open_ == false) {
            return -1;
        }
        return stdc:ftell(fp_);
    }

    /* set file position. */
    void const seek(intptr pos) {
        if (is_open_ == false) {
            return;
        }
        stdc:fseek(fp_, pos, 0);
    }

    /*
    read data.
    stop at end of file.
    return number of bytes read.
    */
    intptr read(mutable void ^dst, intptr nbytes) {
        if (is_open_ == false) {
            return 0;
        }
        nread = stdc:fread(dst, 1, nbytes, fp_);
        return nread;
    }

    /* read until end of line. */
    String read_line() {
        String s;
        if (is_open_) {
            while () {
                char ch;
                nread = read(^ch, sizeof(ch));
                if (nread < sizeof(ch)) {
                    break;
                }
                s += ch;
                if (ch == '\n') {
                    break;
                }
            }
        }
        return s;
    }

    /*
    write data.
    return number of bytes written.
    */
    intptr write(void ^src, intptr nbytes) {
        if (is_open_ == false) {
            return 0;
        }
        nwritten = stdc:fwrite(src, 1, nbytes, fp_);
        return nwritten;
    }

    /* close the file. */
    void close() {
        if (fp_) {
            stdc:fclose(fp_);
            fp_ = nullptr;
        }
        is_open_ = false;
    }

    /* move operator. */
    op<--(mutable File^ rhs) {
        is_open_ = rhs^.is_open_;
        rhs^.is_open_ = false;
        fp_ <-- rhs^.fp_;
    }

/* private api */

    /* open the file. */
    bool open(
        String^ filename,
        const char[] mode,
        FileState state
    ) {
        /* copy filename so we can turn it into a c string. */
        fn_str = filename^;
        fn = fn_str.c_str();

        /* close the current file. */
        close();

        /* the file must exist. */
        if (state == kMustExist) {
            fp = stdc:fopen(fn, "r");
            if (fp) {
                stdc:fclose(fp);
            }
            if (fp == nullptr) {
                return false;
            }
        } else
        /* the file must not exist. */
        if (state == kMustNotExist) {
            fp = stdc:fopen(fn, "r");
            if (fp) {
                stdc:fclose(fp);
                return false;
            }
        }

        /* open the file. */
        fp_ = stdc:fopen(fn, mode);

        /* update status. */
        is_open_ = (fp_ != nullptr);

        return is_open_;
    }
}

} /* slids namespace */
