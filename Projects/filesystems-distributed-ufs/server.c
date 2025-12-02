#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include "udp.h"
#include "protocol.h"
#include "ufs.h"

#define BUFFER_SIZE (1000)
#define NUMENTINBLOCK (UFS_BLOCK_SIZE / sizeof(dir_ent_t))
#define MAXFILESIZE (UFS_BLOCK_SIZE * DIRECT_PTRS)
#define MAX(a, b) ((a) > (b) ? (a) : (b))

typedef unsigned char uchar;
typedef unsigned int uint;

bool validInInodeBitmap(uint *bmap, int inum);
bool inumIsValid(int inum, uint *bmap, int numInodes);
bool validInDataBitmap(uint *bmap, int ind);
void setIthBitmap(uint *bmap, int i);
int setFirstAvailableBmap(uint *bmap, int bitNum);
void writeIthBitToFile(uint *bmap, int bmapStart, int i, int fd, bool writeOne);

// server code
int main(int argc, char *argv[]) {
    if (argc != 3){
        fprintf(stderr, "usage should be server [portnum] [file-system-image]\n");
        exit(1);
    }

    int port = atoi(argv[1]);
    int sd = UDP_Open(port);
    assert(sd > 0);
    //open the file image and read in the meta data.
    int fd = open(argv[2], O_RDWR);
    if (fd == -1){
        fprintf(stderr, "image does not exist\n");
        exit(1);
    }
    //read superblock
    super_t superBlock;
    read(fd, &superBlock, sizeof(super_t));
    //read inode bitmap
    uint inodeBmap[superBlock.inode_bitmap_len * UFS_BLOCK_SIZE / sizeof(uint)];
    lseek(fd, superBlock.inode_bitmap_addr * UFS_BLOCK_SIZE, SEEK_SET);
    read(fd, inodeBmap, superBlock.inode_bitmap_len * UFS_BLOCK_SIZE);
    //read data bitmap
    uint dataBmap[superBlock.data_bitmap_len * UFS_BLOCK_SIZE / sizeof(uint)];
    lseek(fd, superBlock.data_bitmap_addr * UFS_BLOCK_SIZE, SEEK_SET);
    read(fd, dataBmap, superBlock.data_bitmap_len * UFS_BLOCK_SIZE);
    //read inode table
    inode_t inodeTable[superBlock.inode_region_len * UFS_BLOCK_SIZE / sizeof(inode_t)];
    lseek(fd, superBlock.inode_region_addr * UFS_BLOCK_SIZE, SEEK_SET);
    read(fd, inodeTable, sizeof(inodeTable));
    int dataBlockStart = superBlock.data_region_addr;

    mfs_svr_msg_t returnMsg;
    inode_t inode;
    inode_t pInode;
    int offset = 0;
    int nbytes = 0;
    int pInum;
    while (1){
        struct sockaddr_in clientAddr;
        struct mfs_clt_msg_t clientMsg;
        UDP_Read(sd, &clientAddr, (char *)&clientMsg, sizeof(mfs_clt_msg_t));

        switch (clientMsg.ft){
            case LOOKUP:
                memset(&returnMsg, 0, sizeof(returnMsg));
                returnMsg.success = false;
                //check if pinum is valid
                if (!inumIsValid(clientMsg.inum, inodeBmap, superBlock.num_inodes)){
                    UDP_Write(sd, &clientAddr, (char *)(&returnMsg), sizeof(struct mfs_svr_msg_t));
                    break;
                }

                pInode = inodeTable[clientMsg.inum];
                if (pInode.type == UFS_DIRECTORY){
                    for (int i = 0; i < DIRECT_PTRS; i++){
                        if (pInode.direct[i] == -1) continue;
                        lseek(fd, pInode.direct[i] * UFS_BLOCK_SIZE, SEEK_SET);
                        dir_ent_t ents[NUMENTINBLOCK];
                        read(fd, ents, UFS_BLOCK_SIZE);
                        for (int j = 0; j < NUMENTINBLOCK; j++){
                            if (ents[j].inum != -1 && strcmp(clientMsg.entName, ents[j].name) == 0){
                                returnMsg.inum = ents[j].inum;
                                returnMsg.success = true;
                                break;
                            }
                        }
                        if (returnMsg.success){
                            break;
                        }
                    }
                }
                UDP_Write(sd, &clientAddr, (char *)(&returnMsg), sizeof(struct mfs_svr_msg_t));
                break;

            case STAT:
                memset(&returnMsg, 0, sizeof(returnMsg));
                returnMsg.success = false;
                //check if pinum is valid
                if (!inumIsValid(clientMsg.inum, inodeBmap, superBlock.num_inodes)){
                    UDP_Write(sd, &clientAddr, (char *)(&returnMsg), sizeof(struct mfs_svr_msg_t));
                    break;
                }
                //looking for stat                
                inode = inodeTable[clientMsg.inum];
                returnMsg.stat.type = inode.type;
                returnMsg.stat.size = inode.size;
                returnMsg.success = true;
                UDP_Write(sd, &clientAddr, (char *)(&returnMsg), sizeof(struct mfs_svr_msg_t));
                break;

            case WRITE:
                memset(&returnMsg, 0, sizeof(returnMsg));
                returnMsg.success = false;
                //check if inum and nbytes is valid
                if (!inumIsValid(clientMsg.inum, inodeBmap, superBlock.num_inodes) || clientMsg.nbytes < 0 || clientMsg.nbytes > 4096){
                    UDP_Write(sd, &clientAddr, (char *)(&returnMsg), sizeof(struct mfs_svr_msg_t));
                    break;
                }
                offset = clientMsg.offset;
                nbytes = clientMsg.nbytes;
                //check if offset is valid
                if (offset < 0 || offset + nbytes > MAXFILESIZE){
                    UDP_Write(sd, &clientAddr, (char *)(&returnMsg), sizeof(struct mfs_svr_msg_t));
                    break;      
                }
                //try to write
                inode = inodeTable[clientMsg.inum];
                if (inode.type == UFS_REGULAR_FILE){
                    //determine if there is extra data block needed
                    int activeLastBlockInd = inode.size == 0 ? -1 : (inode.size - 1) / UFS_BLOCK_SIZE;
                    int newLastBlockInd = offset + nbytes == 0 ? -1 : (offset + nbytes - 1) / UFS_BLOCK_SIZE;
                    if (newLastBlockInd > activeLastBlockInd){
                        // look for free data block, update inode and data bitmap, and write()
                        bool foundFreeBlock = false;
                        for (int i = 0; i < superBlock.num_data; i++){
                            int bmapInd = i / 32;
                            int bitShift = 31 - (i % 32);
                            if ((dataBmap[bmapInd] & (0x01 << bitShift)) == 0){
                                foundFreeBlock = true;
                                dataBmap[bmapInd] |= (0x01 << bitShift);
                                for (int j = 0; j < DIRECT_PTRS; j++){
                                    if (inode.direct[j] == -1){
                                        inode.direct[j] = superBlock.data_region_addr + i;
                                        inode.size = MAX(inode.size, offset + nbytes);
                                        //write inode and data bitmap to file
                                        lseek(fd, superBlock.inode_region_addr * UFS_BLOCK_SIZE + clientMsg.inum * sizeof(inode_t), SEEK_SET);
                                        inodeTable[clientMsg.inum] = inode;
                                        write(fd, &inode, sizeof(inode_t));
                                        lseek(fd, superBlock.data_bitmap_addr * UFS_BLOCK_SIZE + bmapInd * sizeof(uint), SEEK_SET);
                                        write(fd, &dataBmap[bmapInd], sizeof(uint));
                                        break;
                                    }
                                }
                                break;
                            }
                        }
                        if (!foundFreeBlock){
                            UDP_Write(sd, &clientAddr, (char *)(&returnMsg), sizeof(struct mfs_svr_msg_t));
                            break;  
                        }
                    }
                    // write() data block to file and fsync
                    if (newLastBlockInd == activeLastBlockInd){
                        lseek(fd, inode.direct[newLastBlockInd] * UFS_BLOCK_SIZE + offset % UFS_BLOCK_SIZE, SEEK_SET);
                        write(fd, clientMsg.buffer, clientMsg.nbytes);
                    }else{
                        if (offset % UFS_BLOCK_SIZE != 0 && activeLastBlockInd != -1){
                            lseek(fd, inode.direct[activeLastBlockInd] * UFS_BLOCK_SIZE + offset % UFS_BLOCK_SIZE, SEEK_SET);
                            write(fd, clientMsg.buffer, UFS_BLOCK_SIZE - (offset % UFS_BLOCK_SIZE));
                            lseek(fd, inode.direct[newLastBlockInd] * UFS_BLOCK_SIZE, SEEK_SET);
                            write(fd, &(clientMsg.buffer[UFS_BLOCK_SIZE - (offset % UFS_BLOCK_SIZE)]), clientMsg.nbytes - (UFS_BLOCK_SIZE - (offset % UFS_BLOCK_SIZE)));
                        }else{
                            lseek(fd, inode.direct[newLastBlockInd] * UFS_BLOCK_SIZE + offset % UFS_BLOCK_SIZE, SEEK_SET);
                            write(fd, clientMsg.buffer, clientMsg.nbytes);
                        }
                    }
                    fsync(fd);
                    returnMsg.success = true;
                }
                UDP_Write(sd, &clientAddr, (char *)(&returnMsg), sizeof(struct mfs_svr_msg_t));
                break;

            case READ:
                memset(&returnMsg, 0, sizeof(returnMsg));
                returnMsg.success = false;
                //check if inum and nbytes is valid
                if (!inumIsValid(clientMsg.inum, inodeBmap, superBlock.num_inodes) || clientMsg.nbytes < 0 || clientMsg.nbytes > 4096){
                    UDP_Write(sd, &clientAddr, (char *)(&returnMsg), sizeof(struct mfs_svr_msg_t));
                    break;
                }
                inode = inodeTable[clientMsg.inum];
                offset = clientMsg.offset;
                nbytes = clientMsg.nbytes;
                //check if offset is valid
                if (offset < 0 || offset + nbytes > inode.size){
                    UDP_Write(sd, &clientAddr, (char *)(&returnMsg), sizeof(struct mfs_svr_msg_t));
                    break;      
                }
                int startBlockInd = offset / UFS_BLOCK_SIZE;
                int endBlockInd =  (offset + nbytes - 1) / UFS_BLOCK_SIZE;
                //read data block and write to returnMsg
                if (startBlockInd == endBlockInd){
                    lseek(fd, (inode.direct[startBlockInd]) * UFS_BLOCK_SIZE, SEEK_SET);
                    char block[UFS_BLOCK_SIZE];
                    read(fd, block, UFS_BLOCK_SIZE);
                    memcpy(returnMsg.buffer, &block[offset % UFS_BLOCK_SIZE], nbytes);
                }else{
                    lseek(fd, (inode.direct[startBlockInd]) * UFS_BLOCK_SIZE, SEEK_SET);
                    char block1[UFS_BLOCK_SIZE];
                    read(fd, block1, UFS_BLOCK_SIZE);
                    memcpy(returnMsg.buffer, &block1[offset % UFS_BLOCK_SIZE], UFS_BLOCK_SIZE - (offset % UFS_BLOCK_SIZE));

                    lseek(fd, (inode.direct[startBlockInd + 1]) * UFS_BLOCK_SIZE, SEEK_SET);
                    char block2[UFS_BLOCK_SIZE];
                    read(fd, block2, UFS_BLOCK_SIZE);
                    memcpy(&(returnMsg.buffer[nbytes - (UFS_BLOCK_SIZE - offset % UFS_BLOCK_SIZE)]), block2, 
                    clientMsg.nbytes - (UFS_BLOCK_SIZE - (offset % UFS_BLOCK_SIZE)));
                }
                returnMsg.success = true;
                UDP_Write(sd, &clientAddr, (char *)(&returnMsg), sizeof(struct mfs_svr_msg_t));
                break;

            case CREAT:
                memset(&returnMsg, 0, sizeof(returnMsg));
                returnMsg.success = false;
                //check if inum and name len is valid
                if (!inumIsValid(clientMsg.inum, inodeBmap, superBlock.num_inodes) || strlen(clientMsg.entName) >= 28 ||
                inodeTable[clientMsg.inum].type != UFS_DIRECTORY || 
                inodeTable[clientMsg.inum].size > UFS_BLOCK_SIZE * DIRECT_PTRS - sizeof(dir_ent_t)){
                    UDP_Write(sd, &clientAddr, (char *)(&returnMsg), sizeof(struct mfs_svr_msg_t));
                    break;
                }
                pInode = inodeTable[clientMsg.inum];
                pInum = clientMsg.inum;
                //check if name already exist, if does, return success
                for (int i = 0; i < DIRECT_PTRS; i++){
                    if (pInode.direct[i] == -1) continue;
                    // read data block
                    lseek(fd, (pInode.direct[i]) * UFS_BLOCK_SIZE, SEEK_SET);
                    dir_ent_t entPtr[NUMENTINBLOCK];
                    read(fd, entPtr, UFS_BLOCK_SIZE);
                    for (int j = 0; j < NUMENTINBLOCK; j++){
                        if (entPtr[j].inum == -1) continue;
                        if (strcmp(clientMsg.entName, entPtr[j].name) == 0){
                            returnMsg.success = true;
                            UDP_Write(sd, &clientAddr, (char *)(&returnMsg), sizeof(struct mfs_svr_msg_t));
                            break;
                        }
                    }
                }
                if (returnMsg.success) break;
                //name doesn't exist, create new one and write() pinode, bitmap, datablock, 
                // to file (consider both parent and child) and fsync

                // First, update new inode
                int newInum = setFirstAvailableBmap(inodeBmap, superBlock.inode_num);
                if (newInum == -1){
                    UDP_Write(sd, &clientAddr, (char *)(&returnMsg), sizeof(struct mfs_svr_msg_t));
                    break;
                }else{
                    setIthBitmap(inodeBmap, newInum);
                }
                inode_t newInode;
                newInode.type = clientMsg.type;
                for (int i = 0; i < DIRECT_PTRS; i++){
                    newInode.direct[i] = -1;
                }
                if (newInode.type == UFS_DIRECTORY){
                    newInode.size = 2 * sizeof(dir_ent_t);
                    //allocate new data block for . and ..
                    int rc = setFirstAvailableBmap(dataBmap, superBlock.num_data);
                    if (rc == -1){
                        //no data block available for writing entry of . and ..
                        UDP_Write(sd, &clientAddr, (char *)(&returnMsg), sizeof(struct mfs_svr_msg_t));
                        break;
                    }else{
                        writeIthBitToFile(dataBmap, superBlock.data_bitmap_addr, rc - superBlock.data_bitmap_addr, fd, true);
                        newInode.direct[0] = rc + superBlock.data_region_addr;
                        dir_ent_t newDB[2];
                        strcpy(newDB[0].name, ".");
                        newDB[0].inum = newInum;
                        strcpy(newDB[1].name, "..");
                        newDB[1].inum = clientMsg.inum;
                        lseek(fd, (superBlock.superBlock.data_region_addr + rc) * UFS_BLOCK_SIZE, SEEK_SET);
                        write(fd, newDB, sizeof(dir_ent_t) * 2);
                    }
                }else{
                    newInode.size = 0;
                }

                //Then, we need to modify pInode, parent data bitmap, parent data block
                pInode.size += sizeof(dir_ent_t);
                bool needNewDBForPinode = true;
                for (int i = 0; i < DIRECT_PTRS; i++){
                    if (pInode.direct[i] == -1){
                        continue;
                    }else{
                        dir_ent_t entPtr[NUMENTINBLOCK];
                        lseek(fd, pInode.direct[i] * UFS_BLOCK_SIZE, SEEK_SET);
                        read(fd, entPtr, UFS_BLOCK_SIZE);
                        for (int j = 0; j < NUMENTINBLOCK; j++){
                            if (entPtr[j].inum == -1){
                                needNewDBForPinode = false;
                                entPtr[j].inum = newInum;
                                strcpy(entPtr[j].name, clientMsg.entName);
                                lseek(fd, pInode.direct[i] * UFS_BLOCK_SIZE + j * sizeof(dir_ent_t), SEEK_SET);
                                write(fd, &entPtr[j], sizeof(dir_ent_t));
                                break;
                            }
                        }
                    }
                    if (needNewDBForPinode == false) break;
                }
                if (needNewDBForPinode){
                    int rc = setFirstAvailableBmap(dataBmap, superBlock.num_data);
                    //there must be free space since we checked in the beginning
                    for (int i = 0; i < DIRECT_PTRS; i++){
                        if (pInode.direct[i] == -1){
                            pInode.direct[i] = rc;
                            dir_ent_t newEnt;
                            strcpy(newEnt.name, clientMsg.entName);
                            newEnt.inum = newInum;
                            //write new data block
                            lseek(fd, pInode.direct[i] * UFS_BLOCK_SIZE, SEEK_SET);
                            write(fd, &newEnt, sizeof(dir_ent_t));
                            //write data bitmap
                            writeIthBitToFile(dataBmap, superBlock.data_bitmap_addr, rc, fd, true);
                        }
                    }
                }

                //write parent Inode to file
                lseek(fd, superBlock.inode_region_addr * UFS_BLOCK_SIZE + pInum * sizeof(inode_t), SEEK_SET);
                inodeTable[clientMsg.inum] = pInode;
                write(fd, &pInode, sizeof(inode_t));
                //write child inode and child inode bitmap to file
                lseek(fd, superBlock.inode_region_addr * UFS_BLOCK_SIZE + newInum * sizeof(inode_t), SEEK_SET);
                inodeTable[newInum] = newInode;
                write(fd, &newInode, sizeof(inode_t)); 
                writeIthBitToFile(inodeBmap, superBlock.inode_bitmap_addr, newInum, fd, true);
                //fsync and return the message
                fsync(fd);
                returnMsg.success = true;
                UDP_Write(sd, &clientAddr, (char *)(&returnMsg), sizeof(struct mfs_svr_msg_t));
                break;

            case UNLINK:
                memset(&returnMsg, 0, sizeof(returnMsg));
                returnMsg.success = false;
                //check if inum and name is valid
                if (!inumIsValid(clientMsg.inum, inodeBmap, superBlock.num_inodes) || strlen(clientMsg.entName) >= 28){
                    UDP_Write(sd, &clientAddr, (char *)(&returnMsg), sizeof(struct mfs_svr_msg_t));
                    break;
                }
                pInum = clientMsg.inum;
                pInode = inodeTable[pInum];
                bool foundName = false;
                int targetInum = -1;
                int targetEntBlockInd = -1;
                int targetEntInd = -1;
                bool isTheOnlyEnt = false;
                for (int i = 0; i < DIRECT_PTRS; i++){
                    if (pInode.direct[i] == -1) continue;
                    dir_ent_t entPtr[NUMENTINBLOCK];
                    lseek(fd, pInode.direct[i] * UFS_BLOCK_SIZE, SEEK_SET);
                    read(fd, entPtr, UFS_BLOCK_SIZE);
                    int count = 0;
                    for (int j = 0; j < NUMENTINBLOCK; j++){
                        if (entPtr[j].inum == -1) continue;
                        count++;
                        if (strcmp(entPtr[j].name, clientMsg.entName) == 0){
                            foundName = true;
                            targetInum = entPtr[j].inum;
                            targetEntBlockInd = i;
                            targetEntInd = j;
                        }
                    }
                    if (foundName){
                        if (count == 1){
                            isTheOnlyEnt = true;
                        }
                        break;
                    }
                }
                // if name not found, return true
                if (!foundName){
                    returnMsg.success = true;
                    UDP_Write(sd, &clientAddr, (char *)(&returnMsg), sizeof(struct mfs_svr_msg_t));
                    break;
                }else{
                    inode_t targetInode = inodeTable[targetInum];
                    if (targetInode.type == UFS_DIRECTORY && targetInode.size > 2 * sizeof(dir_ent_t)){
                        UDP_Write(sd, &clientAddr, (char *)(&returnMsg), sizeof(struct mfs_svr_msg_t));
                        break;
                    }
                    // name found and valid to be deleted, update update child: Inode bit map, data bit map
                    // also update parent: Inode, data bitmap(maybe), data block

                    //first modify child
                    writeIthBitToFile(inodeBmap, superBlock.inode_bitmap_addr, targetInum, fd, false);
                    for (int i = 0; i < DIRECT_PTRS; i++){
                        if (targetInode.direct[i] == -1) continue;
                        writeIthBitToFile(dataBmap, superBlock.data_bitmap_addr, 
                            targetInode.direct[i] - superBlock.data_region_addr, fd, false);
                    }
                    inodeTable[targetInum] = targetInode;
                    //then modify parent
                    dir_ent_t targetEnt;
                    targetEnt.inum = -1;
                    lseek(fd, pInode.direct[targetEntBlockInd] * UFS_BLOCK_SIZE + targetEntInd * sizeof(dir_ent_t), SEEK_SET);
                    write(fd, &targetEnt, sizeof(dir_ent_t));
                    //check if the target entity is the only one in datablock, if it is, update bit map
                    if (isTheOnlyEnt){
                        writeIthBitToFile(dataBmap, superBlock.data_bitmap_addr, 
                            pInode.direct[targetEntBlockInd] - superBlock.data_region_addr, fd, false);
                        pInode.direct[targetEntBlockInd] = -1;
                    }
                    //finally, write pInode
                    pInode.size -= sizeof(dir_ent_t);
                    lseek(fd, superBlock.inode_region_addr * UFS_BLOCK_SIZE + pInum * sizeof(inode_t), SEEK_SET);
                    inodeTable[pInum] = pInode;
                    write(fd, &pInode, sizeof(inode_t));
                    returnMsg.success = true;
                }
                fsync(fd);
                UDP_Write(sd, &clientAddr, (char *)(&returnMsg), sizeof(struct mfs_svr_msg_t));
                break;

            case SHUTDOWN:
                memset(&returnMsg, 0, sizeof(returnMsg));
                fsync(fd);
                returnMsg.success = true;
                UDP_Write(sd, &clientAddr, (char *)(&returnMsg), sizeof(struct mfs_svr_msg_t));
                exit(0);
                break;

            default:
                fprintf(stdout, "receive a message with invalid function type");
                break;
        }
    }

    return 0; 
}

bool validInInodeBitmap(uint *bmap, int inum){
    int bmapInd = inum / 32;
    int bitShift = 31 - (inum % 32);
    return ((bmap[bmapInd] & (0x01 << bitShift)) > 0);
}

bool validInDataBitmap(uint *bmap, int ind){
    int bmapInd = ind / 32;
    int bitShift = 31 - (ind % 32);
    return ((bmap[bmapInd] & (0x01 << bitShift)) > 0);
}

void setIthBitmap(uint *bmap, int i){
    int bmapInd = i / 32;
    int bitShift = 31 - (i % 32);
    bmap[bmapInd] |= (0x01 << bitShift);
}

//return the first free bit in bitmap and set it to 1 and return the bit position
//return -1 if there isn't available bit in bitmap
int setFirstAvailableBmap(uint *bmap, int bitNum){
    for (int i = 0; i < bitNum; i++){
        int bmapInd = i / 32;
        int bitShift = 31 - (i % 32);
        if ((bmap[bmapInd] & (0x01 << bitShift)) == 0){
            bmap[bmapInd] |= (0x01 << bitShift);
            return i;
        } 
    }
    return -1;
}

void writeIthBitToFile(uint *bmap, int bmapStart, int i, int fd, bool writeOne){
    int bmapInd = i / 32;
    int bitShift = 31 - (i % 32);
    if (writeOne){
        bmap[bmapInd] |= (0x01 << bitShift);
    }else{
        bmap[bmapInd] &= ~(0x01 << bitShift);
    }
    lseek(fd, bmapStart * UFS_BLOCK_SIZE + bmapInd * sizeof(uint), SEEK_SET);
    write(fd, &bmap[bmapInd], sizeof(uint));
}

bool inumIsValid(int inum, uint *bmap, int numInodes){
    return (inum >= 0 && inum < numInodes && validInInodeBitmap(bmap, inum));
}

    