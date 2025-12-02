#include <string.h>
#include <sys/select.h>

#include "mfs.h"
#include "protocol.h"
#include "udp.h"


static struct sockaddr_in serverAddr;
static int sd;

int MFS_Init(char *hostname, int port){
    if (UDP_FillSockAddr(&serverAddr, hostname, port) == -1){
        return -1;
    }

    sd = UDP_Open(0);
    if (sd <= 0){
        return -1;
    }
    return 0;
}

int MFS_Lookup(int pinum, char *name){
    mfs_clt_msg_t message;
    memset(&message, 0, sizeof(message));
    message.ft = LOOKUP;
    message.inum = pinum;
    if (strlen(name) >= 28){
        return -1;
    }
    strcpy(message.entName, name);
    int srVal = 0;
    for (int i = 0; i < 5; i++){
        UDP_Write(sd, &serverAddr, (char *)(&message), sizeof(struct mfs_clt_msg_t));
        //using select to wait for socket to get message
        struct timeval  tvptr;
        tvptr.tv_sec = 5;
        tvptr.tv_usec = 0;
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(sd, &readfds);
        srVal = select(sd + 1, &readfds, NULL, NULL, &tvptr);
        if (srVal == 1) break;
    }
    if (srVal == 1){
        struct mfs_svr_msg_t serverMsg;
        if (UDP_Read(sd, NULL, (char *)(&serverMsg), sizeof(mfs_svr_msg_t)) <= 0){
            return -1;
        }else{
            if (serverMsg.success){
                return serverMsg.inum;
            }else{
                return -1;
            }
        }
    }else{
        return -1;  
    }
}

int MFS_Stat(int inum, MFS_Stat_t *m){
    mfs_clt_msg_t message;
    bzero(&message, sizeof(mfs_clt_msg_t));
    message.ft = STAT;
    message.inum = inum;
    int srVal = 0;
    for (int i = 0; i < 5; i++){
        UDP_Write(sd, &serverAddr, (char *)(&message), sizeof(mfs_clt_msg_t));
        //using select to wait for socket to get message
        struct timeval  tvptr;
        tvptr.tv_sec = 5;
        tvptr.tv_usec = 0;
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(sd, &readfds);
        srVal = select(sd + 1, &readfds, NULL, NULL, &tvptr);
        if (srVal == 1) break;
    }
    if (srVal == 1){
        struct mfs_svr_msg_t serverMsg;
        if (UDP_Read(sd, NULL, (char *)(&serverMsg), sizeof(mfs_svr_msg_t)) <= 0){
            return -1;
        }else{
            if (serverMsg.success) {
                *m = serverMsg.stat;
                return 0;
            } else {
                return -1;
            }
        }
    }else{
        // no response
        return -1;  
    }
}


int MFS_Write(int inum, char *buffer, int offset, int nbytes){
    if (nbytes > 4096 || nbytes < 0) return -1;
    mfs_clt_msg_t message;
    bzero(&message, sizeof(mfs_clt_msg_t));
    message.ft = WRITE;
    message.inum = inum;
    memcpy(message.buffer, buffer, nbytes);
    message.offset = offset;
    message.nbytes = nbytes;
    int srVal = 0;
    for (int i = 0; i < 5; i++){
        UDP_Write(sd, &serverAddr, (char *)(&message), sizeof(mfs_clt_msg_t));
        //using select to wait for socket to get message
        struct timeval  tvptr;
        tvptr.tv_sec = 5;
        tvptr.tv_usec = 0;
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(sd, &readfds);
        srVal = select(sd + 1, &readfds, NULL, NULL, &tvptr);
        if (srVal == 1) break;
    }
    if (srVal == 1){
        struct mfs_svr_msg_t serverMsg;
        if (UDP_Read(sd, NULL, (char *)(&serverMsg), sizeof(mfs_svr_msg_t)) <= 0){
            return -1;
        }else{
            if (serverMsg.success){
                return 0;
            }else{
                return -1;
            }
        }
    }else{
        // no response
        return -1;  
    }
}

int MFS_Read(int inum, char *buffer, int offset, int nbytes){
    if (nbytes > 4096) return -1;
    mfs_clt_msg_t message;
    bzero(&message, sizeof(mfs_clt_msg_t));
    message.ft = READ;
    message.inum = inum;
    message.offset = offset;
    message.nbytes = nbytes;

    int srVal = 0;
    for (int i = 0; i < 5; i++){
        UDP_Write(sd, &serverAddr, (char *)(&message), sizeof(mfs_clt_msg_t));
        //using select to wait for socket to get message
        struct timeval  tvptr;
        tvptr.tv_sec = 5;
        tvptr.tv_usec = 0;
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(sd, &readfds);
        srVal = select(sd + 1, &readfds, NULL, NULL, &tvptr);
        if (srVal == 1) break;
    }
    if (srVal == 1){
        struct mfs_svr_msg_t serverMsg;
        if (UDP_Read(sd, NULL, (char *)(&serverMsg), sizeof(mfs_svr_msg_t)) <= 0){
            return -1;
        }else{
            if (serverMsg.success){
                memcpy(buffer, serverMsg.buffer, nbytes);
                return 0;
            }else{
                return -1;
            }
        }
    }else{
        // no response
        return -1;  
    }
}

int MFS_Creat(int pinum, int type, char *name){
    if (strlen(name) >= 28) return -1;
    mfs_clt_msg_t message;
    bzero(&message, sizeof(mfs_clt_msg_t));
    message.ft = CREAT;
    message.inum = pinum;
    message.type = type;
    strcpy(message.entName, name);

    int srVal = 0;
    for (int i = 0; i < 5; i++){
        UDP_Write(sd, &serverAddr, (char *)(&message), sizeof(mfs_clt_msg_t));
        //using select to wait for socket to get message
        struct timeval  tvptr;
        tvptr.tv_sec = 5;
        tvptr.tv_usec = 0;
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(sd, &readfds);
        srVal = select(sd + 1, &readfds, NULL, NULL, &tvptr);
        if (srVal == 1) break;
    }
    if (srVal == 1){
        struct mfs_svr_msg_t serverMsg;
        if (UDP_Read(sd, NULL, (char *)(&serverMsg), sizeof(mfs_svr_msg_t)) <= 0){
            return -1;
        }else{
            if (serverMsg.success){
                return 0;
            }else{
                return -1;
            }
        }
    }else{
        // no response
        return -1;  
    }
}

int MFS_Unlink(int pinum, char *name){
    if (strlen(name) >= 28) return -1;
    mfs_clt_msg_t message;
    bzero(&message, sizeof(mfs_clt_msg_t));
    message.ft = UNLINK;
    message.inum = pinum;
    strcpy(message.entName, name);

    int srVal = 0;
    for (int i = 0; i < 5; i++){
        UDP_Write(sd, &serverAddr, (char *)(&message), sizeof(mfs_clt_msg_t));
        //using select to wait for socket to get message
        struct timeval  tvptr;
        tvptr.tv_sec = 5;
        tvptr.tv_usec = 0;
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(sd, &readfds);
        srVal = select(sd + 1, &readfds, NULL, NULL, &tvptr);
        if (srVal == 1) break;
    }
    if (srVal == 1){
        struct mfs_svr_msg_t serverMsg;
        if (UDP_Read(sd, NULL, (char *)(&serverMsg), sizeof(mfs_svr_msg_t)) <= 0){
            return -1;
        }else{
            if (serverMsg.success){
                return 0;
            }else{
                return -1;
            }
        }
    }else{
        // no response
        return -1;  
    }

}

int MFS_Shutdown(){
    mfs_clt_msg_t message;
    memset(&message, 0, sizeof(message));
    message.ft = SHUTDOWN;

    int srVal = 0;
    for (int i = 0; i < 5; i++){
        UDP_Write(sd, &serverAddr, (char *)(&message), sizeof(mfs_clt_msg_t));
        //using select to wait for socket to get message
        struct timeval  tvptr;
        tvptr.tv_sec = 5;
        tvptr.tv_usec = 0;
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(sd, &readfds);
        srVal = select(sd + 1, &readfds, NULL, NULL, &tvptr);
        if (srVal == 1) break;
    }
    if (srVal == 1){
        struct mfs_svr_msg_t serverMsg;
        if (UDP_Read(sd, NULL, (char *)(&serverMsg), sizeof(mfs_svr_msg_t)) <= 0){
            return -1;
        }else{
            if (serverMsg.success){
                return 0;
            }else{
                return -1;
            }
        }
    }else{
        // no response
        return -1;  
    }
}