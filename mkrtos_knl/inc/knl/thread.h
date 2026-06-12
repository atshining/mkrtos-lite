#pragma once

#include <types.h>
#include <scheduler.h>
#include <ref.h>
#include <arch.h>
#include <kobject.h>

#define THREAD_MAGIC 0xdeadead //!< 用于栈溢出检测

typedef struct thread
{
    kobject_t kobj;    //!< 线程对象
    sched_t sche;      //!< 调度节点
    sp_info_t sp;      //!< sp信息

    void *usp_bottom; //!< 用户栈低
    size_t usp_size;  //!< 用户栈大小

    umword_t magic; //!< maigc
} thread_t;
