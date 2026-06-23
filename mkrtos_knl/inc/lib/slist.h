#pragma once

#include <types.h>
/**
 * @brief 循环双向链表
 */
typedef struct slist_head
{
	struct slist_head *prev; //!< 前一个
	struct slist_head *next; //!< 后一个
} slist_head_t;
#define SLIST_HEAD_INIT(name) { &(name), &(name) }
#define WRITE_ONCE(var, val) (*((volatile typeof(val) *)(&(var))) = (val))
#define READ_ONCE(var) (*((volatile typeof(var) *)(&(var))))
static inline void INIT_SLIST_HEAD(slist_head_t *list)
{
    WRITE_ONCE(list->next, list);
    list->prev = list;
}
static inline void slist_init(slist_head_t *list)
{
	list->prev = list;
	list->next = list;
}
/**
 * @brief 链表是否为空
 *
 * @param list
 * @return mword_t
 */
static inline mword_t slist_is_empty(slist_head_t *list)
{
	return (list->prev == list && list->next == list) ||
		   (list->prev == 0 && list->next == 0);
}

static inline bool_t slist_in_list_check(slist_head_t *head, slist_head_t *item)
{
	slist_head_t *_head = head;

	head = head->next;

	while (head != _head) {
		if (item == head) {
			return TRUE;
		}
		head = head->next;
	}
	return FALSE;
}
/**
 * @brief 在头部添加一个节点
 *
 * @param head
 * @param item
 */
static inline void slist_add(slist_head_t *head, slist_head_t *item)
{
	item->next = head->next;
	item->prev = head;
	head->next->prev = item;
	head->next = item;
}
static inline void slist_add_append(slist_head_t *head, slist_head_t *item)
{
	slist_head_t *tail = head->prev;

	slist_add(tail, item);
}
/**
 * @brief 获取第一个节点
 *
 * @param head
 * @return slist_head_t*
 */
static inline slist_head_t *slist_first(slist_head_t *head)
{
	return head->next;
}
/**
 * @brief 删除一个节点
 *
 * @param item
 */
static inline void slist_del(slist_head_t *item)
{
	item->prev->next = item->next;
	item->next->prev = item->prev;

	slist_init(item);
}

/**
 * @brief 获得结构体的入口
 *
 */
#define slist_entry(ptr, type, member) container_of(ptr, type, member)

/**
 * @brief 遍历每一个节点获得struct的入口
 *
 * @note 条件检测顺序：先检查 !slist_is_empty(head) 再检查迭代终止条件。
 * 空链表上 slist_entry(head->next, ...) 对非嵌入结构体的 head 做
 * container_of 在严格意义上属于未定义行为，但因 &(pos)->member 运算
 * 自抵消（(head - offset) + offset = head），编译器实践中不会产生错误代码。
 * 将空链表检查放在首位可确保空链表时立即终止，不依赖 &(pos)->member 比较。
 */
#define slist_foreach(pos, head, member)                        \
	for (pos = slist_entry((head)->next, typeof(*pos), member); \
		 !slist_is_empty(head) && &(pos)->member != (head);     \
		 pos = slist_entry((pos)->member.next, typeof(*pos), member))

#define slist_foreach_not_next(pos, head, member)               \
	for (pos = slist_entry((head)->next, typeof(*pos), member); \
		 !slist_is_empty(head) && &(pos)->member != (head);)

#define slist_next_entry(pos, head, member) \
	slist_entry((pos)->member.next, typeof(*pos), member)

/**
 * @brief 安全遍历 — 允许在循环体中删除当前节点
 *
 * 循环体执行前将下一个节点预取到 tmp，因此 slist_del(pos) 后迭代器仍能正确推进。
 * 仅安全于删除当前节点 pos，不保证删除其他节点后迭代正确。
 */
#define slist_foreach_safe(pos, tmp, head, member)                      \
	for (pos = slist_entry((head)->next, typeof(*pos), member),         \
	     tmp = slist_entry((pos)->member.next, typeof(*pos), member);   \
	     &(pos)->member != (head);                                       \
	     pos = tmp,                                                       \
	     tmp = slist_entry((tmp)->member.next, typeof(*tmp), member))
