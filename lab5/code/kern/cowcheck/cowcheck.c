/* Independent COW tests authorized by the user; never injected into grade. */
#ifdef LAB5_COW_TEST
#include <vmm.h>
#include <pmm.h>
#include <kmalloc.h>
#include <string.h>
#include <stdio.h>
#include <error.h>

#define DATA 0x400000
#define READONLY 0x800000
#define ALIAS 0xc00000
static struct mm_struct *space(void)
{
    struct mm_struct *mm=mm_create();
    assert(mm!=NULL);
    struct Page *root=alloc_page();
    assert(root!=NULL);
    mm->pgdir=page2kva(root);
    memcpy(mm->pgdir,boot_pgdir_va,PGSIZE);
    return mm;
}
static void drop(struct mm_struct *mm)
{
    exit_mmap(mm);
    free_page(kva2page(mm->pgdir));
    mm_destroy(mm);
}
static pte_t *entry(struct mm_struct *mm, uintptr_t addr)
{
    pte_t *p=get_pte(mm->pgdir,addr,0);
    assert(p!=NULL && (*p&PTE_V));
    return p;
}
static int value(struct mm_struct *mm, uintptr_t addr)
{
    return *(int *)((char *)page2kva(pte2page(*entry(mm,addr)))+PGOFF(addr));
}
static void check(bool ok, const char *name)
{
    assert(ok);
    cprintf("[COW] %s PASS\n",name);
}
void cow_selftest(void)
{
    kmalloc_trim();
    size_t free_before=nr_free_pages(),heap_before=kallocated();
    struct mm_struct *parent=space(),*child=space(),*grand=space();
    assert(mm_map(parent,DATA,PGSIZE,VM_READ|VM_WRITE,NULL)==0);
    assert(mm_map(parent,READONLY,PGSIZE,VM_READ,NULL)==0);
    struct Page *data=pgdir_alloc_page(parent->pgdir,DATA,PTE_U|PTE_R|PTE_W|PTE_A|PTE_D);
    struct Page *ro=pgdir_alloc_page(parent->pgdir,READONLY,PTE_U|PTE_R|PTE_A);
    assert(data!=NULL && ro!=NULL);
    memset(page2kva(data),0,PGSIZE);memset(page2kva(ro),0,PGSIZE);
    *(int *)page2kva(data)=41;*(int *)page2kva(ro)=73;
    size_t before_fork=nr_free_pages();
    assert(dup_mmap(child,parent)==0);
    check(pte2page(*entry(child,DATA))==data && page_ref(data)==2 &&
          (*entry(parent,DATA)&(PTE_W|PTE_COW))==PTE_COW &&
          (*entry(child,DATA)&(PTE_W|PTE_COW))==PTE_COW,"fork shares physical page and revokes writes");
    check(before_fork-nr_free_pages()==3,"fork allocates page tables, not data pages");
    check(pte2page(*entry(child,READONLY))==ro && !(*entry(child,READONLY)&PTE_COW),
          "genuine read-only page has no COW marker");
    check(cow_resolve_write(child,READONLY)==-E_INVAL,"read-only fault is rejected");
    int input=99;
    check(copy_to_user(child,(void *)READONLY,&input,sizeof(input))==0 && value(parent,READONLY)==73,
          "kernel copy cannot override read-only VMA");
    assert(dup_mmap(grand,child)==0);
    check(page_ref(data)==3 && pte2page(*entry(grand,DATA))==data,"nested fork retains COW provenance");
    assert(copy_to_user(child,(void *)DATA,&input,sizeof(input)));
    check(value(child,DATA)==99 && value(parent,DATA)==41 && value(grand,DATA)==41 &&
          pte2page(*entry(child,DATA))!=data && page_ref(data)==2,
          "kernel copyout splits shared COW page");
    check(cow_resolve_write(grand,DATA)==0 && pte2page(*entry(grand,DATA))!=data && page_ref(data)==1,
          "shared write produces private physical page");
    size_t before_upgrade=nr_free_pages();
    check(cow_resolve_write(parent,DATA)==0 && pte2page(*entry(parent,DATA))==data &&
          (*entry(parent,DATA)&PTE_W) && !(*entry(parent,DATA)&PTE_COW) &&
          nr_free_pages()==before_upgrade,"last reference upgrades in place without allocation");

    /* Controlled, sequential analogue of a Dirty-COW class permission bypass:
     * an unchecked kernel alias changes a read-only shared physical page.
     * This unsafe action exists ONLY in this independent test build. */
    *(int *)page2kva(ro)=123;
    check(value(child,READONLY)==123 && value(grand,READONLY)==123,
          "unsafe kernel-alias write contaminates read-only sharers (simulation)");
    *(int *)page2kva(ro)=73;
    check(!copy_to_user(parent,(void *)READONLY,&input,sizeof(input)) &&
          value(parent,READONLY)==73 && value(child,READONLY)==73,
          "fixed copyout rejects bypass and preserves every sharer");

    /* Replay a stale-pin interleaving: writer A keeps an alias to the old
     * shared page; mapper B replaces A's virtual mapping; the stale writer
     * then changes other sharers instead of A's now-private mapping. */
    int *stale_pin=page2kva(ro);
    struct Page *replacement=alloc_page();assert(replacement!=NULL);
    memcpy(page2kva(replacement),page2kva(ro),PGSIZE);
    assert(page_insert(parent->pgdir,replacement,READONLY,PTE_U|PTE_R|PTE_A)==0);
    *stale_pin=321;
    check(value(parent,READONLY)==73 && value(child,READONLY)==321,
          "stale-pin interleaving writes old shared page after remap (simulation)");
    *stale_pin=73;
    check(!copy_to_user(parent,(void *)READONLY,&input,sizeof(input)) &&
          value(parent,READONLY)==73 && value(child,READONLY)==73,
          "fixed path rechecks current VMA/PTE and never follows stale pin");

    /* Exhaust real PMM pages to exercise allocation failure, without changing
     * the allocator or adding a production fault-injection switch. */
    struct mm_struct *other=space();
    assert(dup_mmap(other,parent)==0);
    pte_t saved=*entry(parent,DATA);
    struct Page *shared=pte2page(saved);
    int saved_ref=page_ref(shared);
    list_entry_t held;list_init(&held);
    struct Page *page;
    while((page=alloc_page())!=NULL) list_add(&held,&page->page_link);
    check(cow_resolve_write(parent,DATA)==-E_NO_MEM && *entry(parent,DATA)==saved &&
          page_ref(shared)==saved_ref && value(parent,DATA)==41,
          "OOM leaves original PTE, reference count and bytes unchanged");
    while(!list_empty(&held)) {
        list_entry_t *le=list_next(&held);list_del(le);
        free_page(le2page(le,page_link));
    }
    assert(cow_resolve_write(parent,DATA)==0);
    check(pte2page(*entry(parent,DATA))!=shared,"COW retries successfully after OOM");
    drop(other);drop(grand);drop(child);drop(parent);
    kmalloc_trim();
    check(nr_free_pages()==free_before && kallocated()==heap_before,
          "all mappings, references, page tables and objects reclaimed");
    cprintf("COW KERNEL SELFTESTS PASSED\n");
}
#endif
