/* Intrusive circular doubly linked list. */
#pragma once

#include <kernel/types.h>

struct list_node {
    struct list_node *prev, *next;
};
/* A list head is a node that is never an element. */
typedef struct list_node list_t;

#define LIST_INIT(name) { &(name), &(name) }

static inline void list_init(list_t *head) { head->prev = head->next = head; }
static inline bool list_empty(const list_t *head) { return head->next == head; }

static inline void __list_insert(struct list_node *node, struct list_node *prev,
                                 struct list_node *next)
{
    node->prev = prev;
    node->next = next;
    prev->next = node;
    next->prev = node;
}
static inline void list_push_front(list_t *head, struct list_node *node)
{
    __list_insert(node, head, head->next);
}
static inline void list_push_back(list_t *head, struct list_node *node)
{
    __list_insert(node, head->prev, head);
}
static inline void list_insert_before(struct list_node *pos, struct list_node *node)
{
    __list_insert(node, pos->prev, pos);
}
/* Unlinks and re-initialises the node, so removing twice is harmless. */
static inline void list_remove(struct list_node *node)
{
    node->prev->next = node->next;
    node->next->prev = node->prev;
    node->prev = node->next = node;
}
/* True when the (initialised) node is on some list. */
static inline bool list_linked(const struct list_node *node)
{
    return node->next != node && node->next != NULL;
}
static inline struct list_node *list_pop_front(list_t *head)
{
    if (list_empty(head)) return NULL;
    struct list_node *node = head->next;
    list_remove(node);
    return node;
}

#define list_entry(node, type, member) container_of(node, type, member)
#define list_first(head, type, member) list_entry((head)->next, type, member)
#define list_last(head, type, member) list_entry((head)->prev, type, member)
#define list_next(pos, member) list_entry((pos)->member.next, __typeof__(*(pos)), member)

#define list_for_each(pos, head, member)                                       \
    for (pos = list_entry((head)->next, __typeof__(*pos), member);             \
         &pos->member != (head);                                               \
         pos = list_entry(pos->member.next, __typeof__(*pos), member))

/* Safe against removal of `pos`. */
#define list_for_each_safe(pos, tmp, head, member)                             \
    for (pos = list_entry((head)->next, __typeof__(*pos), member),             \
        tmp = list_entry(pos->member.next, __typeof__(*pos), member);          \
         &pos->member != (head);                                               \
         pos = tmp, tmp = list_entry(tmp->member.next, __typeof__(*tmp), member))
