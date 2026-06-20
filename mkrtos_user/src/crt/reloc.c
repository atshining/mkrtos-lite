/**
 * @brief
 *
 */
#include "app.h"
// extern int __text_start__;
// extern int __data_start__;
// extern int __got_start__;
// extern int __got_end__;
// extern int __rel_start__;
// extern int __rel_end__;
enum {
    REL_NONE = 0,
    REL_SYMBOLIC = -100,
    REL_USYMBOLIC,
    REL_GOT,
    REL_PLT,
    REL_RELATIVE,
    REL_OFFSET,
    REL_OFFSET32,
    REL_COPY,
    REL_SYM_OR_REL,
    REL_DTPMOD,
    REL_DTPOFF,
    REL_TPOFF,
    REL_TPOFF_NEG,
    REL_TLSDESC,
    REL_FUNCDESC,
    REL_FUNCDESC_VAL,
};
#define ELF32_R_INFO(sym, type)		(((sym) << 8) + ((type) & 0xff))

/* ARM 重定位类型 — 覆盖 enum 中的自定义值 */
#define R_ARM_RELATIVE  23

#define R_TYPE(x) ((x) & 255)
#define R_SYM(x) ((x) >> 8)
#define R_INFO ELF32_R_INFO
/**
 * gbase: 内存基地址
 * tbase: text的首地址
 */
void _reloc(unsigned int *gbase, unsigned int tbase)
{
    int i;
    unsigned int s;
    unsigned int offset;
    unsigned int gs, ge, ts;
    unsigned int *rs, *re;
    unsigned int *pointer;
    unsigned int ds;

    app_info_t *app = (void *)tbase;
    ds = (unsigned int)app->i.data_start;
    gs = (unsigned int)app->i.got_start;
    ge = (unsigned int)app->i.got_end;
    ts = (unsigned int)app->i.text_start;

    for (i = 0, s = gs; s < ge; s += 4, i++)
    {
        if (gbase[i] >= ds)
        {
            offset = gbase[i] - ds;
            gbase[i] = offset + (unsigned int)gbase;
        }
        else
        {
            offset = gbase[i] - ts;
            gbase[i] = offset + tbase;
        }
    }
    rs = (unsigned int *)(app->i.rel_start + tbase);
    re = (unsigned int *)(app->i.rel_end + tbase);
    // rel
    for (i = 0, s = (unsigned int)rs; s < (unsigned int)re; s += 8, i += 2)
    {
        offset = rs[i] - ds;
        pointer = (unsigned int *)((unsigned int)gbase + offset);
        switch (R_TYPE(rs[i + 1]))
        {
        case R_ARM_RELATIVE:
        {
            if (*pointer >= ds)
            {
                offset = *pointer - ds;
                *pointer = offset + (unsigned int)gbase;
            }
            else
            {
                offset = *pointer - ts;
                *pointer = offset + (unsigned int)tbase;
            }
        }
        break;
        // case REL_OFFSET:
        //     addend -= (size_t)reloc_addr;
        case REL_SYMBOLIC:
        case REL_GOT:
        case REL_PLT:
            // *reloc_addr = sym_val + addend;
            break;
        }
    }
    return;
}