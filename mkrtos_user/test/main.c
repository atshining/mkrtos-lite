
#include <unistd.h>
int main(int args, char *argv[])
{
    int ret;

    ret = open("/open/uart0", O_RDWR);
    while (1)
        ;
    return 0;
}
