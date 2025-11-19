#include <stdio.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <assert.h>
#include <fcntl.h>
#include <stdbool.h>
#include <string.h>

#include "xcheck.h"
#include "types.h"
#include "fs.h"
#include "param.h"

void *fileInMem;

struct dinode *getIthInode(int i);
bool isDataInBound(uint addr);
void *getAddrByBlock(uint bNum);
struct dinode *getInodeByInum(ushort i);
bool blockInUsedInBmap(uint bn);


// convert to intel byte order
ushort
xshort(ushort x)
{
  ushort y;
  uchar *a = (uchar*)&y;
  a[0] = x;
  a[1] = x >> 8;
  return y;
}

uint
xint(uint x)
{
  uint y;
  uchar *a = (uchar*)&y;
  a[0] = x;
  a[1] = x >> 8;
  a[2] = x >> 16;
  a[3] = x >> 24;
  return y;
}

int main(int argc, char *argv[]){
    if (argc != 2){
        fprintf(stderr, "Usage: xcheck <file_system_image>\n");
        exit(1);
    }
    int fd = open(argv[1], O_RDONLY);
    struct stat statbuf;
    assert(0 == fstat(fd, &statbuf));
    fileInMem = mmap(NULL, statbuf.st_size, PROT_READ, MAP_SHARED, fd, 0);
    assert(fileInMem != MAP_FAILED);

    // 1. Each inode is either unallocated or one of the valid types
    for (int i = 0; i < NINODES; i++){
        struct dinode *currInode = getIthInode(i);
        ushort currType = xshort(currInode->type);
        if (currType != 0 && currType != T_DIR && currType != T_FILE && currType != T_DEV){
            fprintf(stderr, "ERROR: bad inode.\n");
            exit(1);
        }
    }

    // 2. for in-use inodes, each address that is used by inode is valid 
    //      (points to a valid datablock address within the image).
    for (int i = 0; i < NINODES; i++){
        struct dinode *currInode = getIthInode(i);
        ushort currType = xshort(currInode->type);
        if (currType != 0){
            // Direct 
            for (int j = 0; j < NDIRECT; j++){
                if (currInode->addrs[j] != 0 && !isDataInBound(xint(currInode->addrs[j]))){
                    fprintf(stderr, "ERROR: bad direct address in inode.\n");
                    exit(1);
                }
            }
            // Indirect
            if (currInode->addrs[NDIRECT] == 0) continue;
            if (!isDataInBound(xint(currInode->addrs[NDIRECT]))){
                fprintf(stderr, "ERROR: bad indirect address in inode.\n");
                exit(1);
            }
            // Pointers in Indirect
            uint *indirect;
            indirect = getAddrByBlock(xint(currInode->addrs[NDIRECT]));
            for (int j = 0; j < NINDIRECT; j++){
                if (indirect[j] != 0 && !isDataInBound(xint(indirect[j]))){
                    fprintf(stderr, "ERROR: bad indirect address in inode.\n");
                    exit(1);
                }
            }
        }   
    }

    // 3. Root directory exists, its inode number is 1, 
    // and the parent of the root directory is itself. 
    struct dinode *root = getInodeByInum(ROOTINO);
    struct dirent *ents = (struct dirent *)getAddrByBlock(xint(root->addrs[0]));
    struct dirent *dot = &ents[0];
    struct dirent *dotdot = &ents[1];
    if (root->type != T_DIR){
        fprintf(stderr, "ERROR: root directory does not exist.\n");
        exit(1);   
    }
    if (dot->inum != ROOTINO || dotdot->inum != ROOTINO 
        || strncmp(dot->name, ".", DIRSIZ) != 0 || strncmp(dotdot->name, "..", DIRSIZ) != 0){
            fprintf(stderr, "ERROR: root directory does not exist.\n");
            exit(1);
    }

    // 4. Each directory contains . and .. entries, 
    // and the . entry points to the directory itself. 
    for (int i = 0; i < NINODES; i++){
        struct dinode *currInode = getIthInode(i);
        ushort currType = xshort(currInode->type);
        if (currType == T_DIR){
            struct dirent *currFirstEnt = getAddrByBlock(xint(currInode->addrs[0]));
            if (strncmp(currFirstEnt->name, ".", DIRSIZ) != 0){
                fprintf(stderr, "ERROR: directory not properly formatted.\n");
                exit(1);
            }
            ushort currInum = xshort(currFirstEnt->inum);
            struct dinode *pointTo = getInodeByInum(currInum);
            if (pointTo != currInode){
                fprintf(stderr, "ERROR: directory not properly formatted.\n");
                exit(1);
            }

            // check ".."
            currFirstEnt++;
            if (strncmp(currFirstEnt->name, "..", DIRSIZ) != 0){
                fprintf(stderr, "ERROR: directory not properly formatted.\n");
                exit(1);
            }
        }   
    }

    // 5. For in-use inodes, each address in use is also marked in use in the bitmap.

    // First Let's get all direct addr and indirect addr.
    uint directAddrs[FSSIZE] = {0};
    int numDirectAddrs = 0;
    uint indirectAddrs[FSSIZE] = {0};
    int numIndirectAddrs = 0;
    for (int i = 0; i < NINODES; i++){
        struct dinode *currInode = getIthInode(i);
        if (currInode->type != 0){
            for (int j = 0; j < NDIRECT; j++){
                if (currInode->addrs[j] != 0){
                    directAddrs[numDirectAddrs++] = xint(currInode->addrs[j]);
                }
            }

            uint indirect = xint(currInode->addrs[NDIRECT]);
            if (indirect != 0){
                indirectAddrs[numIndirectAddrs++] = indirect;
                uint *dataBlock = (uint *)getAddrByBlock(indirect);
                for (int j = 0; j < NINDIRECT; j++){
                    if (dataBlock[j] != 0){
                        indirectAddrs[numIndirectAddrs++] = dataBlock[j];
                    }
                }
            }
        }
    }
    // Then we check 5
    for (int i = 0; i < FSSIZE; i++){
        if ((directAddrs[i] != 0 && !blockInUsedInBmap(directAddrs[i])) || (indirectAddrs[i] != 0 && !blockInUsedInBmap(indirectAddrs[i]))){
            fprintf(stderr, "ERROR: address used by inode but marked free in bitmap.\n");
            exit(1);
        }
    }
    
    // 6. For blocks marked in-use in bitmap, the block should actually be in-use.
    char *bitmap = (char *)fileInMem + BMAPSTART * BSIZE;
    char *bitmapPtr = bitmap;
    uint currDataBlock = 0;
    for (int i = 0; i < FSSIZE - DATASTART; i++){
        u8 byte = i / 8;
        u8 bit = i % 8;
        if ((bitmap[byte] & (0x01 << bit)) > 0){
            //look for data block, if not used, that's an error
            bool found = false;
            for (int k = 0; k < FSSIZE; k++){
                if (directAddrs[k] == currDataBlock + DATASTART || indirectAddrs[k] == currDataBlock + DATASTART){
                    found = true;
                    break;
                }
            }
            if (!found){
                fprintf(stderr, "ERROR: bitmap marks block in use but it is not in use.\n");
                exit(1);
            }
        }
        currDataBlock++;
    }

    // 7. For in-use inodes, each direct address in use is only used once.
    
    // First, let's get all inode in use.
    struct dinode *inodeInUse[NINODES]; 
    int numInodeInUse = 0;
    for (int i = 0; i < NINODES; i++){
        struct dinode *currInode = getIthInode(i);
        if (currInode->type != 0){
            inodeInUse[numInodeInUse++] = currInode;
        }
    }

    // Let's check 7
    bool daInUse[FSSIZE] = {false};
    for (int i = 0; i < numInodeInUse; i++){
        for (int j = 0; j < NDIRECT; j++){
            if (inodeInUse[i]->addrs[j] != 0){
                if (daInUse[inodeInUse[i]->addrs[j]] == true){
                    fprintf(stderr, "ERROR: direct address used more than once.\n");
                    exit(1);
                }else{
                    daInUse[inodeInUse[i]->addrs[j]] = true;
                }
            }
        }
    }

    // 8. For in-use inodes, each indirect address in use is only used once. 
    for (int i = 0; i < numInodeInUse; i++){
        if (inodeInUse[i]->addrs[NDIRECT] == 0){
            continue;
        }
        daInUse[inodeInUse[i]->addrs[NDIRECT]] = true;
        uint *indirect = (uint *)getAddrByBlock(inodeInUse[i]->addrs[NDIRECT]);
        for (int j = 0; j < NINDIRECT; j++){
            if (daInUse[indirect[j]] == true){
                fprintf(stderr, "ERROR: indirect address used more than once.\n");
                exit(1);
            }else{
                daInUse[indirect[j]] = true;
            }
        }
    }

    // 9. For all inodes marked in use, 
    // each must be referred to in at least one directory.

    // 10. For each inode number that is referred to in a valid directory, 
    // it is actually marked in use.
    
    // We have checked Root Inode before.
    bool inumInUse[NINODES] = {false};
    inumInUse[1] = true;
    for (int i = 2; i < NINODES; i++){
        struct dinode *currInode = getInodeByInum(xshort(i));
        if (currInode->type != 0){
            inumInUse[i] = true;
        }
    }

    // Here we also want to prepare an array for reference count for check 11
    // Here we prepare an array for ref count of dir for check 12
    bool inumReferredInParent[NINODES] = {false};
    inumReferredInParent[1] = true;
    uint referCount[NINODES] = {0};
    uint referCountDir[NINODES] = {0};
    for (int i = 0; i < numInodeInUse; i++){
        struct dinode *parent = inodeInUse[i];
        if (parent->type != T_DIR) continue;
        for (int j = 0; j < NDIRECT; j++){
            if (parent->addrs[j] != 0){
                struct dirent *currEnt = getAddrByBlock(xint(parent->addrs[j]));
                // don't count . and ..
                for (int k = 2; k < NDIRENT; k++){
                    if (currEnt[k].inum == 0) continue;
                    inumReferredInParent[currEnt[k].inum] = true;
                    struct dinode *fileInode = getInodeByInum(currEnt[k].inum);
                    if (fileInode->type == T_FILE){
                        referCount[currEnt[k].inum]++;
                    }else if (fileInode->type == T_DIR){
                        referCountDir[currEnt[k].inum]++;
                    }
                }
            }
        }
        if (parent->addrs[NDIRECT] != 0){
            uint *ptrs = getAddrByBlock(xint(parent->addrs[NDIRECT]));
            for (int j = 0; j < NINDIRECT; j++){
                struct dirent *currEnt = getAddrByBlock(xint(ptrs[j]));
                for (int k = 0; k < NDIRENT; k++){
                    inumReferredInParent[currEnt[k].inum] = true;
                }
            }
        }
    }

    //check 9
    for (int i = 2; i < NINODES; i++){
        if (inumInUse[i] == true && inumReferredInParent[i] == false){
            fprintf(stderr, "ERROR: inode marked use but not found in a directory.\n");
            exit(1);
        }
    }

    //check 10
    for (int i = 2; i < NINODES; i++){
        if (inumReferredInParent[i] == true && inumInUse[i] == false){
            fprintf(stderr, "ERROR: inode referred to in directory but marked free.\n");
            exit(1);
        }
    }

    // 11. Reference counts (number of links) for regular files match 
    // the number of times file is referred to in directories
    for (int i = 2; i < NINODES; i++){
        struct dinode *currInode = getInodeByInum(i);
        if (currInode->type == T_FILE){
            if (currInode->nlink != referCount[i]){
                fprintf(stderr, "ERROR: bad reference count for file.\n");
                exit(1);
            }
        }
    }

    // 12. No extra links allowed for directories
    for (int i = 1; i < NINODES; i++){
        if (referCountDir[i] > 1){
            fprintf(stderr, "ERROR: directory appears more than once in file system.\n");
            exit(1);
        }
    }



    assert(0 == munmap(fileInMem, statbuf.st_size));
    close(fd);
}

struct dinode *getIthInode(int i){
    return (struct dinode *)((char *)fileInMem + INODESTART * BSIZE + i * sizeof(struct dinode));
}

struct dinode *getInodeByInum(ushort i){
    return (struct dinode *)((char *)fileInMem + INODESTART * BSIZE + (i - 1) * sizeof(struct dinode));
}

bool isDataInBound(uint addr){
    if (addr >= DATASTART && addr < FSSIZE){
        return true;
    }
    return false;
}

void *getAddrByBlock(uint bNum){
    return (void *)((char *)fileInMem + BSIZE * bNum);
}

bool blockInUsedInBmap(uint bn){
    if (bn < DATASTART || bn >= FSSIZE) {
        return false;
    }
    uint idx = bn - DATASTART;
    int bytePos = idx / 8;
    int bitPos = idx % 8;
    u8 *byte = (u8 *)fileInMem + BMAPSTART * BSIZE;
    return (byte[bytePos] & (0x01 << bitPos) != 0);
}


