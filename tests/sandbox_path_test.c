#include <assert.h>
#include <stdio.h>
#include "storage/sandbox_path.h"

#define CHECK(root, path, expected) \
    assert(sandbox_path_allowed(root,sizeof(root),path)==(expected))
int main(void) {
    const char root[]="/ram";
    const char rootfs[]="/";
    const char unrestricted[]="";
    const char unterminated[]={'/','r','a','m'};
    CHECK(root,"/ram",1);
    CHECK(root,"/ram/",1);
    CHECK(root,"/ram/a/b",1);
    CHECK(root,"/ram//a",1);
    CHECK(root,"/ra",0);
    CHECK(root,"/ramdisk",0);
    CHECK(root,"/data",0);
    CHECK(root,"ram/a",0);
    CHECK(root,"/ram/../data",0);
    CHECK(root,"/ram/a/../../data",0);
    CHECK(root,"/ram/./a",0);
    CHECK(root,"/ram/.../a",1);
    CHECK(rootfs,"/data/file",1);
    CHECK(rootfs,"/../data",0);
    CHECK(unrestricted,"/ram/../data",1);
    CHECK(unrestricted,"relative",0);
    CHECK(unterminated,"/ram/a",0);
    assert(!sandbox_path_allowed(NULL,4,"/ram"));
    assert(!sandbox_path_allowed(root,sizeof(root),NULL));
    assert(!sandbox_path_allowed(root,0,"/ram"));
    puts("sandbox path tests: PASS");
    return 0;
}
