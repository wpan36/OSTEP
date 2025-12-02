#include <stdbool.h>
#include "mfs.h"

typedef enum FuncType{
    INIT = 0, 
    LOOKUP,
    STAT,
    WRITE,
    READ,
    CREAT,
    UNLINK,
    SHUTDOWN
} FuncType;

typedef struct mfs_clt_msg_t{
    FuncType ft;
    int inum;
    char entName[28];
    char buffer[4096];
    int offset;
    int nbytes;
    int type;
} mfs_clt_msg_t;

typedef struct mfs_svr_msg_t{
    int inum;
    bool success;
    MFS_Stat_t stat;
    char buffer[4096];
} mfs_svr_msg_t;