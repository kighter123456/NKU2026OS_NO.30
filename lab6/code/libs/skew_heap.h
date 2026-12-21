#ifndef __LIBS_SKEW_HEAP_H__
#define __LIBS_SKEW_HEAP_H__

// 斜堆（skew heap / 自适应二叉堆）节点：每个节点保存父指针和左右孩子指针。
// 斜堆不需要额外的秩或颜色信息，通过在合并时交换左右孩子自我调整，
// 因此进程只需在 PCB 中静态嵌入一个节点，无需为优先队列额外分配内存。
struct skew_heap_entry {
     struct skew_heap_entry *parent, *left, *right;
};

typedef struct skew_heap_entry skew_heap_entry_t;

// 比较器约定：a 应排在 b 前面时返回 -1，相等返回 0，否则返回 1。
// skew_heap_merge 只判断返回值是否等于 -1，所以比较器必须返回归一化后的结果。
typedef int(*compare_f)(void *a, void *b);

static inline void skew_heap_init(skew_heap_entry_t *a) __attribute__((always_inline));
static inline skew_heap_entry_t *skew_heap_merge(
     skew_heap_entry_t *a, skew_heap_entry_t *b,
     compare_f comp);
static inline skew_heap_entry_t *skew_heap_insert(
     skew_heap_entry_t *a, skew_heap_entry_t *b,
     compare_f comp) __attribute__((always_inline));
static inline skew_heap_entry_t *skew_heap_remove(
     skew_heap_entry_t *a, skew_heap_entry_t *b,
     compare_f comp) __attribute__((always_inline));

// 将节点初始化为孤立节点（无父、无左右孩子）。
// 插入堆之前必须初始化，避免把 PCB 中残留的旧指针带入堆结构。
static inline void
skew_heap_init(skew_heap_entry_t *a)
{
     a->left = a->right = a->parent = NULL;
}

// 合并两个斜堆并返回新的堆根（递归实现）：
//   * 任一为空则直接返回另一个；
//   * 用 comp 比较两个堆根，较小者（comp(a,b) == -1）作为新根，
//     把该根的右子树与另一堆递归合并，再把它原来的左子树与合并结果交换；
//   * 维护新子树根的 parent 指针（子树内部指针由递归调用保证）。
// "每次合并无条件交换左右孩子"正是斜堆的自平衡策略，均摊复杂度为 O(log n)。
static inline skew_heap_entry_t *
skew_heap_merge(skew_heap_entry_t *a, skew_heap_entry_t *b,
                compare_f comp)
{
     if (a == NULL) return b;
     else if (b == NULL) return a;
     
     skew_heap_entry_t *l, *r;
     if (comp(a, b) == -1)
     {
          r = a->left;
          l = skew_heap_merge(a->right, b, comp);
          
          a->left = l;
          a->right = r;
          if (l) l->parent = a;

          return a;
     }
     else
     {
          r = b->left;
          l = skew_heap_merge(a, b->right, comp);
          
          b->left = l;
          b->right = r;
          if (l) l->parent = b;

          return b;
     }
}

// 插入节点 b：先把 b 初始化为孤立节点，再与堆 a 合并；返回新的堆根。
static inline skew_heap_entry_t *
skew_heap_insert(skew_heap_entry_t *a, skew_heap_entry_t *b,
                 compare_f comp)
{
     skew_heap_init(b);
     return skew_heap_merge(a, b, comp);
}

// 从堆 a 中删除指定节点 b（并非只能删除堆根）：
//   1. 合并 b 的左右子树得到替代子树 rep；
//   2. 把 rep 的父指针改为 b 原来的父节点 p；
//   3. 若 p 存在，把 p 指向 b 的孩子指针改为指向 rep，堆根不变；
//      若 b 就是堆根（p == NULL），则 rep 成为新的堆根并返回。
// 调用者删除后应自行把 b 重新初始化为孤立节点（如 stride_dequeue 所做）。
static inline skew_heap_entry_t *
skew_heap_remove(skew_heap_entry_t *a, skew_heap_entry_t *b,
                 compare_f comp)
{
     skew_heap_entry_t *p   = b->parent;
     skew_heap_entry_t *rep = skew_heap_merge(b->left, b->right, comp);
     if (rep) rep->parent = p;
     
     if (p)
     {
          if (p->left == b)
               p->left = rep;
          else p->right = rep;
          return a;
     }
     else return rep;
}

#endif    /* !__LIBS_SKEW_HEAP_H__ */
