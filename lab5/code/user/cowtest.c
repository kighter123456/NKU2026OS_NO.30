#include <ulib.h>
#include <stdio.h>
#include <string.h>

static volatile int shared_data[1024] __attribute__((aligned(4096)))={17};
static volatile int exit_store[1024] __attribute__((aligned(4096)))={-1};
static unsigned char cross_page[8192] __attribute__((aligned(4096)))={1};
static const volatile int readonly_data[1024] __attribute__((section(".rodata"),aligned(4096)))={73};

int main(void)
{
    int child=fork();assert(child>=0);
    if(child==0) {
        shared_data[0]=31;
        assert(shared_data[0]==31);
        int grand=fork();assert(grand>=0);
        if(grand==0) { shared_data[0]=47;assert(shared_data[0]==47);exit(47); }
        int status;
        assert(waitpid(grand,&status)==0 && status==47);
        assert(shared_data[0]==31);
        exit(31);
    }
    int status;
    assert(waitpid(child,&status)==0 && status==31);
    assert(shared_data[0]==17);
    shared_data[0]=19;
    assert(shared_data[0]==19);
    cprintf("COW user nested writes isolated.\n");

    child=fork();assert(child>=0);
    if(child==0) {
        assert(exit_store[0]==-1);
        for(int i=0;i<4;++i) yield();
        assert(exit_store[0]==-1);
        exit(123);
    }
    assert(waitpid(child,(int *)&exit_store[0])==0);
    assert(exit_store[0]==123);
    cprintf("COW wait copyout passed.\n");

    child=fork();assert(child>=0);
    if(child==0) { shared_data[0]=29;exit(29); }
    shared_data[0]=23;
    assert(waitpid(child,&status)==0 && status==29 && shared_data[0]==23);
    cprintf("COW parent-first write isolated.\n");

    child=fork();assert(child>=0);
    if(child==0) {
        assert(cross_page[4094]==0 && cross_page[4097]==0);
        exit(0x12345678);
    }
    assert(waitpid(child,(int *)(cross_page+4094))==0);
    int unaligned_status;
    memcpy(&unaligned_status,cross_page+4094,sizeof(unaligned_status));
    assert(unaligned_status==0x12345678);
    cprintf("COW cross-page kernel copyout passed.\n");

    child=fork();assert(child>=0);
    if(child==0) { *(volatile int *)&readonly_data[0]=99;exit(0); }
    assert(waitpid(child,&status)==0 && status!=0);
    assert(readonly_data[0]==73);
    cprintf("COW genuine read-only write rejected.\n");
    cprintf("COW USER TESTS PASSED\n");
    return 0;
}
