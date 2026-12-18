#ifndef ZEROOS_STORAGE_SANDBOX_PATH_H
#define ZEROOS_STORAGE_SANDBOX_PATH_H

/* Pure lexical check. The caller must supply a bounded, NUL-terminated
 * kernel copy of the user path and an immutable process root. This does not
 * itself constrain open descriptors, mount changes or filesystem aliases. */
static inline int sandbox_path_allowed(const char *root, unsigned root_capacity,
                                       const char *path) {
    unsigned root_length=0, cursor;
    if (!root || !root_capacity || !path || path[0]!='/')
        return 0;
    if (!root[0])
        return 1;
    while (root_length<root_capacity && root[root_length])
        ++root_length;
    if (root_length==root_capacity || root[0]!='/')
        return 0;
    if (root_length==1) {
        cursor=1;
    } else {
        for (unsigned i=0; i<root_length; ++i) {
            if (!path[i] || path[i]!=root[i])
                return 0;
        }
        if (path[root_length] && path[root_length]!='/')
            return 0;
        cursor=root_length;
    }
    while (path[cursor]) {
        unsigned start, length;
        while (path[cursor]=='/')
            ++cursor;
        if (!path[cursor])
            break;
        start=cursor;
        while (path[cursor] && path[cursor]!='/')
            ++cursor;
        length=cursor-start;
        if ((length==1 && path[start]=='.') ||
            (length==2 && path[start]=='.' && path[start+1]=='.'))
            return 0;
    }
    return 1;
}
#endif
