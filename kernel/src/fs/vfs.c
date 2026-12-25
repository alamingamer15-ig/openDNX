#include "fs/vfs.h"
#include "sched/task.h"
#include "fs/ext2.h"
#include "device/device.h"
#include "mm/heap.h"
/* The VFS currently has two backing stores: a bounded in-memory namespace
 * (NODE_*) and a mounted ext2 volume (disk_fs). Disk nodes are opened as
 * kind==2 file descriptions; RAM nodes and pipes use the other kinds. */
#define NODE_MAX 2048u
#define PROC_MAX 16u
#define FD_MAX 32u
#define FILE_MAX 96u
#define PIPE_MAX 16u
#define PIPE_CAPACITY 4096u
#define NAME_MAX 63u
#define DATA_MAX (16u * 1024u * 1024u)
#define NODE_FILE 1u
#define NODE_DIR 2u
#define S_IFREG 0100000u
#define S_IFDIR 0040000u
typedef struct {
 uint8_t used,type,linked,open_refs;
 uint32_t mode,uid,gid;
 uint64_t ino,size;
 int16_t parent,child,next;
 char name[NAME_MAX+1u];
 uint8_t *data;
 size_t capacity;
} node_t;
typedef struct { uint8_t used,refs; uint16_t node; uint32_t flags; uint64_t offset; uint8_t kind,pipe_index,pipe_end,reserved; dnl_ext2_inode_t ext2_inode; uint32_t ext2_number; dnl_device_t *device; } file_t;
typedef struct { uint8_t used,refs; uint16_t reserved; uint32_t readers,writers; uint64_t head,tail; uint8_t data[PIPE_CAPACITY]; } pipe_t;
typedef struct { uint8_t used; uint64_t pid; uint16_t mask; uint32_t uid,gid; int16_t fds[FD_MAX]; uint32_t fd_flags[FD_MAX]; char cwd[256]; } proc_fds_t;
typedef struct __attribute__((packed)) {
 uint64_t ino; int64_t off; uint16_t reclen; uint8_t type; char name[];
} linux_dirent64_t;
static node_t nodes[NODE_MAX];
static file_t files[FILE_MAX];
static pipe_t pipes[PIPE_MAX];
static proc_fds_t proc_fds[PROC_MAX];
static uint64_t next_ino=2;
static dnl_ext2_fs_t *disk_fs;
static uint8_t vfs_ready;
static volatile uint32_t lock_word;
/* VFS state and ext2 calls are serialized under this lock. IRQ state is
 * saved so unlock restores the caller's prior interrupt state, not blindly
 * enabling interrupts in a context that entered with them disabled. */
static uint64_t lock_fs(void){uint64_t f;__asm__ volatile("pushfq; popq %0; cli":"=r"(f)::"memory");while(__atomic_exchange_n(&lock_word,1u,__ATOMIC_ACQUIRE))__asm__ volatile("pause");return f;}
static void unlock_fs(uint64_t f){__atomic_store_n(&lock_word,0u,__ATOMIC_RELEASE);if(f&(1ull<<9))__asm__ volatile("sti":::"memory");}
static void zero(void *p,size_t n){uint8_t *b=p;for(size_t i=0;i<n;i++)b[i]=0;}
static size_t slen(const char *s){size_t n=0;while(s&&s[n])n++;return n;}
static int eq(const char *a,const char *b){size_t i=0;while(a[i]&&b[i]&&a[i]==b[i])i++;return a[i]==b[i];}
static void scopy(char *d,const char *s,size_t n){size_t i=0;while(i<n&&s[i]){d[i]=s[i];i++;}d[i]=0;}
/* Linux DAC checks choose exactly one permission class: owner, matching
 * group, or other. Root bypasses read/write checks but still needs an execute
 * bit to execute a regular file, matching the usual Unix root rule. */
static int mode_allows(uint32_t uid,uint32_t gid,uint32_t owner,uint32_t group,
                       uint32_t mode,unsigned requested){
 if(uid==0u){if(requested&1u)return (mode&0111u)!=0;return 1;}
 unsigned shift=uid==owner?6u:(gid==group?3u:0u);
 return (((mode>>shift)&requested)==requested);
}
static node_t *node(int i){return i>=0&&(unsigned)i<NODE_MAX&&nodes[i].used?&nodes[i]:0;}
static proc_fds_t *proc(uint64_t pid){for(unsigned i=0;i<PROC_MAX;i++)if(proc_fds[i].used&&proc_fds[i].pid==pid)return &proc_fds[i];return 0;}
static int child_find(int parent,const char *name){node_t *p=node(parent);if(!p||p->type!=NODE_DIR)return -20;for(int i=p->child;i>=0;i=nodes[i].next)if(nodes[i].used&&eq(nodes[i].name,name))return i;return -2;}
static int node_alloc(int parent,const char *name,unsigned type,unsigned mode){for(unsigned i=1;i<NODE_MAX;i++)if(!nodes[i].used){node_t *n=&nodes[i];zero(n,sizeof(*n));n->used=n->linked=1;n->type=type;n->mode=mode&07777u;n->uid=0;n->gid=0;n->ino=next_ino++;n->parent=(int16_t)parent;n->child=n->next=-1;scopy(n->name,name,NAME_MAX);node_t *p=node(parent);if(!p||p->type!=NODE_DIR){n->used=0;return -20;}n->next=p->child;p->child=(int16_t)i;return (int)i;}return -28;}
static int resolve(proc_fds_t *p,const char *path){
 if(!p||!path||!path[0])return -2;
 int cur=0;const char*s=path;while(*s=='/')s++;
 while(*s){
  char part[NAME_MAX+1];size_t n=0;
  while(s[n]&&s[n]!='/'){if(n>=NAME_MAX)return -36;part[n]=s[n];n++;}
  part[n]=0;s+=n;while(*s=='/')s++;
  node_t*x=node(cur);if(!x||x->type!=NODE_DIR)return -20;
  if(!mode_allows(p->uid,p->gid,x->uid,x->gid,x->mode,1u))return -13;
  if(n==1&&part[0]=='.')continue;
  if(n==2&&part[0]=='.'&&part[1]=='.'){if(x->parent>=0)cur=x->parent;continue;}
  cur=child_find(cur,part);if(cur<0)return cur;
 }
 node_t*last=node(cur);
 if(path[slen(path)-1]=='/'&&(!last||last->type!=NODE_DIR))return -20;
 return cur;
}
/* Resolve relative paths from a directory descriptor and check search
 * permission before every component, including '.' and '..'. */
static int resolve_from(proc_fds_t*p,int base,const char*path){
 if(!p||!path||!path[0])return -2;
 int cur=path[0]=='/'?0:base;const char*s=path;while(*s=='/')s++;
 while(*s){
  char part[NAME_MAX+1];size_t n=0;
  while(s[n]&&s[n]!='/'){if(n>=NAME_MAX)return -36;part[n]=s[n];n++;}
  part[n]=0;s+=n;while(*s=='/')s++;
  node_t*x=node(cur);if(!x||x->type!=NODE_DIR)return -20;
  if(!mode_allows(p->uid,p->gid,x->uid,x->gid,x->mode,1u))return -13;
  if(n==1&&part[0]=='.')continue;
  if(n==2&&part[0]=='.'&&part[1]=='.'){if(x->parent>=0)cur=x->parent;continue;}
  cur=child_find(cur,part);if(cur<0)return cur;
 }
 node_t*last=node(cur);
 if(path[slen(path)-1]=='/'&&(!last||last->type!=NODE_DIR))return -20;
 return cur;
}
static int normalize_absolute_path(const char *input,char output[256]){
 if(!input||input[0]!='/')return -22;
 size_t marks[128],depth=0,out=1;output[0]='/';output[1]=0;
 const char *p=input;while(*p=='/')p++;
 while(*p){
  size_t n=0;while(p[n]&&p[n]!='/')n++;
  if(n>NAME_MAX)return -36;
  if(n==1&&p[0]=='.'){p+=n;while(*p=='/')p++;continue;}
  if(n==2&&p[0]=='.'&&p[1]=='.'){if(depth)out=marks[--depth];output[out]=0;p+=n;while(*p=='/')p++;continue;}
  if(depth>=128u)return -36;
  marks[depth++]=out;
  if(out>1u){if(out+1u>=256u)return -36;output[out++]='/';}
  if(out+n>=256u)return -36;
  for(size_t i=0;i<n;i++)output[out++]=p[i];
  output[out]=0;p+=n;while(*p=='/')p++;
 }
 return 0;
}
static int make_absolute_path(const char *cwd,const char *path,char output[256]){
 if(!cwd||!path||!path[0])return -2;
 char joined[512];size_t c=slen(cwd),p=slen(path);
 if(path[0]=='/'){if(p>=sizeof(joined))return -36;for(size_t i=0;i<=p;i++)joined[i]=path[i];}
 else{size_t slash=(c&&cwd[c-1]=='/')?0u:1u;if(c+slash+p>=sizeof(joined))return -36;
  for(size_t i=0;i<c;i++)joined[i]=cwd[i];size_t at=c;if(slash)joined[at++]='/';for(size_t i=0;i<=p;i++)joined[at+i]=path[i];}
 return normalize_absolute_path(joined,output);
}
static int parent_path(const char *path,int *parent,char name[NAME_MAX+1]){if(!path||!path[0])return -2;char tmp[256];size_t len=slen(path);if(len>255)return -36;scopy(tmp,path,255);while(len>1&&tmp[len-1]=='/')tmp[--len]=0;if(eq(tmp,"/"))return -16;size_t split=len;while(split&&tmp[split-1]!='/')split--;size_t nl=len-split;if(!nl||nl>NAME_MAX)return -22;scopy(name,tmp+split,nl);if(split==0)*parent=0;else if(split==1)*parent=0;else{tmp[split-1]=0;*parent=0;/* caller resolves parent path */return 1;}return 0;}
static int resolve_parent(proc_fds_t *p,const char *path,int *parent,char name[NAME_MAX+1]){int r=parent_path(path,parent,name);if(r==1){char tmp[256];size_t len=slen(path);scopy(tmp,path,255);while(len>1&&tmp[len-1]=='/')tmp[--len]=0;size_t split=len;while(split&&tmp[split-1]!='/')split--;tmp[split-1]=0;*parent=resolve(p,tmp);if(*parent<0)return *parent;}else if(r==0&&path[0]!='/')*parent=0;node_t *n=node(*parent);if(!n)return -2;if(n->type!=NODE_DIR)return -20;return 0;}

/* Check execute/search permission on every ext2 directory traversed by
 * an absolute path. Looking up each growing prefix keeps ext2's own '..'
 * semantics while ensuring a denied parent cannot be bypassed by a full path. */
static int ext2_check_search(proc_fds_t*p,const char*path){
 if(!p||!disk_fs||!path||path[0]!='/')return -22;
 dnl_ext2_inode_t current,next;uint32_t ino;
 if(dnl_ext2_lookup(disk_fs,"/",&current,&ino)!=0)return -5;
 const char*s=path;while(*s=='/')s++;
 char prefix[256]="/";
 while(*s){
  if((current.mode&0xf000u)!=0x4000u)return -20;
  if(!mode_allows(p->uid,p->gid,current.uid,current.gid,current.mode,1u))return -13;
  char part[256];size_t n=0;
  while(s[n]&&s[n]!='/'){if(n>=255u)return -36;part[n]=s[n];n++;}
  part[n]=0;s+=n;while(*s=='/')s++;
  size_t plen=slen(prefix);
  if(plen>1)prefix[plen++]='/';
  if(plen+n>255u)return -36;
  for(size_t i=0;i<n;i++)prefix[plen+i]=part[i];
  prefix[plen+n]=0;
  if(dnl_ext2_lookup(disk_fs,prefix,&next,&ino)!=0)return -2;
  current=next;
 }
 if(path[slen(path)-1]=='/'&&(current.mode&0xf000u)!=0x4000u)return -20;
 if((current.mode&0xf000u)==0x4000u&&
    !mode_allows(p->uid,p->gid,current.uid,current.gid,current.mode,1u))return -13;
 return 0;
}

/* Split an absolute disk path and verify the ext2 parent directory.
 * Creation requires both write and search permission on that directory. */
static int ext2_parent_for_create(proc_fds_t*p,const char*path,
                                  dnl_ext2_inode_t*parent,uint32_t*parent_ino){
 if(!path||path[0]!='/')return -22;
 char tmp[256];size_t len=slen(path);if(len<2||len>255)return -22;
 scopy(tmp,path,255);while(len>1&&tmp[len-1]=='/')tmp[--len]=0;
 size_t split=len;while(split&&tmp[split-1]!='/')split--;
 if(split==len)return -22;
 if(split<=1){tmp[0]='/';tmp[1]=0;}else tmp[split-1]=0;
 int search=ext2_check_search(p,tmp);if(search)return search;
 if(dnl_ext2_lookup(disk_fs,tmp,parent,parent_ino)!=0)return -2;
 if((parent->mode&0xf000u)!=0x4000u)return -20;
 if(!mode_allows(p->uid,p->gid,parent->uid,parent->gid,parent->mode,3u))return -13;
 return 0;
}
static int create_node_at(proc_fds_t *p,int base,const char *path,unsigned type,unsigned mode){
 if(!path||!path[0])return -2;
 char tmp[256];size_t len=slen(path);if(len>255)return -36;scopy(tmp,path,255);
 while(len>1&&tmp[len-1]=='/')tmp[--len]=0;
 if(eq(tmp,"/"))return -16;
 size_t split=len;while(split&&tmp[split-1]!='/')split--;
 size_t nl=len-split;if(!nl||nl>NAME_MAX)return -22;
 char name[NAME_MAX+1];scopy(name,tmp+split,nl);
 int parent;
 if(split==0)parent=base;
 else if(split==1)parent=0;
 else{tmp[split-1]=0;parent=resolve_from(p,path[0]=='/'?0:base,tmp);if(parent<0)return parent;}
 node_t *pn=node(parent);if(!pn)return -2;if(pn->type!=NODE_DIR)return -20;
 if(!mode_allows(p->uid,p->gid,pn->uid,pn->gid,pn->mode,3u))return -13;
 if(child_find(parent,name)>=0)return -17;
 int created=node_alloc(parent,name,type,mode);if(created>=0){node(created)->uid=p->uid;node(created)->gid=p->gid;}return created;
}
static int create_node(proc_fds_t *p,const char *path,unsigned type,unsigned mode){int parent;char name[NAME_MAX+1];int r=resolve_parent(p,path,&parent,name);if(r)return r;if(child_find(parent,name)>=0)return -17;int created=node_alloc(parent,name,type,mode);if(created>=0){node(created)->uid=p->uid;node(created)->gid=p->gid;}return created;}
static file_t *get_file(proc_fds_t *p,int fd){if(!p||fd<3||fd>=(int)FD_MAX)return 0;int i=p->fds[fd];return i>=0&&(unsigned)i<FILE_MAX&&files[i].used?&files[i]:0;}
/* File descriptors refer to shared open-file descriptions. The final
 * reference owns cleanup: pipe endpoint counts, node open_refs, and storage. */
static void file_release(int i){
 if(i<0||(unsigned)i>=FILE_MAX||!files[i].used)return;
 file_t *f=&files[i];
 if(!f->refs||--f->refs)return;
 if(f->kind==1){
  if(f->pipe_index<PIPE_MAX){pipe_t *p=&pipes[f->pipe_index];if(p->used){
   if(f->pipe_end==0&&p->readers)p->readers--;
   if(f->pipe_end==1&&p->writers)p->writers--;
   if(p->refs&&--p->refs==0)zero(p,sizeof(*p));
  }}
 }else if(f->kind==3){
  if(f->device){if(f->device->ops&&f->device->ops->close)(void)f->device->ops->close(f->device);dnl_device_put(f->device);}
 }else if(f->kind!=2){
  node_t *n=node(f->node);if(n&&n->open_refs)n->open_refs--;
  if(n&&!n->linked&&!n->open_refs){(void)kfree(n->data);zero(n,sizeof(*n));}
 }
 zero(f,sizeof(*f));
}
static int stat_fill(node_t *n,dnl_linux_stat_t *s){if(!n||!s)return -14;zero(s,sizeof(*s));s->st_dev=1;s->st_ino=n->ino;s->st_nlink=n->type==NODE_DIR?2:1;s->st_uid=n->uid;s->st_gid=n->gid;s->st_mode=(n->type==NODE_DIR?S_IFDIR:S_IFREG)|n->mode;s->st_size=n->size;s->st_blksize=4096u;s->st_blocks=(n->size+511)/512;return 0;}
int dnl_vfs_init(void){uint64_t f=lock_fs();if(vfs_ready){unlock_fs(f);return 0;}zero(nodes,sizeof(nodes));zero(files,sizeof(files));zero(pipes,sizeof(pipes));zero(proc_fds,sizeof(proc_fds));next_ino=2;disk_fs=0;nodes[0].used=nodes[0].linked=1;nodes[0].type=NODE_DIR;nodes[0].mode=0755;nodes[0].ino=1;nodes[0].parent=-1;nodes[0].child=nodes[0].next=-1;node_alloc(0,"tmp",NODE_DIR,01777);node_alloc(0,"dev",NODE_DIR,0755);node_alloc(0,"proc",NODE_DIR,0555);node_alloc(0,"home",NODE_DIR,0755);node_alloc(0,"etc",NODE_DIR,0755);vfs_ready=1;unlock_fs(f);return 0;}
int dnl_vfs_mount_ext2(dnl_ext2_fs_t *filesystem){if(!filesystem||!filesystem->mounted)return -1;uint64_t f=lock_fs();disk_fs=filesystem;unlock_fs(f);return 0;}
int dnl_vfs_process_init(uint64_t pid){if(!pid)return -1;uint64_t f=lock_fs();proc_fds_t *p=proc(pid);if(p){unlock_fs(f);return 0;}for(unsigned i=0;i<PROC_MAX;i++)if(!proc_fds[i].used){p=&proc_fds[i];break;}if(!p){unlock_fs(f);return -1;}zero(p,sizeof(*p));p->used=1;p->pid=pid;p->mask=0022u;p->uid=0;p->gid=0;p->cwd[0]='/';p->cwd[1]=0;for(unsigned i=0;i<FD_MAX;i++)p->fds[i]=-1;unlock_fs(f);return 0;}
int dnl_vfs_process_set_credentials(uint64_t pid,uint32_t uid,uint32_t gid){
 uint64_t f=lock_fs();proc_fds_t *p=proc(pid);
 if(!p){unlock_fs(f);return -24;}
 p->uid=uid;p->gid=gid;unlock_fs(f);return 0;
}
void dnl_vfs_process_close_all(uint64_t pid){uint64_t f=lock_fs();proc_fds_t *p=proc(pid);if(p){for(int i=3;i<(int)FD_MAX;i++){file_release(p->fds[i]);p->fds[i]=-1;}zero(p,sizeof(*p));}unlock_fs(f);}
void dnl_vfs_close_on_exec(uint64_t pid){uint64_t f=lock_fs();proc_fds_t *p=proc(pid);if(p)for(int fd=3;fd<(int)FD_MAX;fd++){if(p->fds[fd]>=0&&(p->fd_flags[fd]&DNL_VFS_O_CLOEXEC)){int ix=p->fds[fd];p->fds[fd]=-1;p->fd_flags[fd]=0;file_release(ix);}}unlock_fs(f);}
/* Allocate one descriptor for a process. ext2 supports block-allocating
 * writes and truncation; disk-backed O_CREAT still needs directory mutation. */
int64_t dnl_vfs_openat(uint64_t pid,int dirfd,const char *path,uint32_t flags,uint32_t mode){
 uint32_t allowed=3|DNL_VFS_O_CREAT|DNL_VFS_O_EXCL|DNL_VFS_O_TRUNC|DNL_VFS_O_APPEND|DNL_VFS_O_DIRECTORY|DNL_VFS_O_CLOEXEC|DNL_VFS_O_NONBLOCK;
 if((flags&~allowed)||(flags&3)==3||!path||!path[0])return -22;
 uint64_t f=lock_fs();proc_fds_t *p=proc(pid);if(!p){unlock_fs(f);return -24;}
 char cwd_absolute[256];
 if(path[0]!='/'&&dirfd==-100){int cr=make_absolute_path(p->cwd,path,cwd_absolute);if(cr){unlock_fs(f);return cr;}path=cwd_absolute;}
 int base=0;
 if(path[0]!='/'&&dirfd!=-100){file_t *df=get_file(p,dirfd);if(!df){unlock_fs(f);return -9;}node_t *dn=df->kind?0:node(df->node);if(!dn||dn->type!=NODE_DIR){unlock_fs(f);return -20;}base=df->node;}
 /* Character devices registered with the device core are exposed as
  * /dev/<device-name>. Keep a reference for the lifetime of the open-file
  * description so unregister cannot invalidate an active descriptor. */
 if(slen(path)>5u&&path[0]=='/'&&path[1]=='d'&&path[2]=='e'&&path[3]=='v'&&path[4]=='/'){
  const char *name=path+5;int valid=name[0]!=0;
  for(size_t k=0;name[k];++k)if(name[k]=='/'||k>DNL_DEVICE_NAME_MAX)valid=0;
  dnl_device_t *dev=valid?dnl_device_find_ref(name):0;
  if(dev){
   if(dev->device_class!=DNL_DEVICE_CLASS_CHARACTER||!dev->ops||
      ((flags&3)!=DNL_VFS_O_RDONLY&&!(dev->ops->write))||
      ((flags&3)!=DNL_VFS_O_WRONLY&&!(dev->ops->read))){
    dnl_device_put(dev);unlock_fs(f);return -13;
   }
   if(dev->ops->open&&dev->ops->open(dev,flags)!=0){dnl_device_put(dev);unlock_fs(f);return -13;}
   int fd=-1,fi=-1;for(int k=3;k<(int)FD_MAX;k++)if(p->fds[k]<0){fd=k;break;}
   for(unsigned k=0;k<FILE_MAX;k++)if(!files[k].used){fi=(int)k;break;}
   if(fd<0||fi<0){if(dev->ops->close)(void)dev->ops->close(dev);dnl_device_put(dev);unlock_fs(f);return -24;}
   file_t *of=&files[fi];zero(of,sizeof(*of));of->used=1;of->refs=1;
   of->kind=3;of->flags=flags;of->device=dev;p->fds[fd]=(int16_t)fi;p->fd_flags[fd]=flags&DNL_VFS_O_CLOEXEC;
   unlock_fs(f);return fd;
  }
 }
 int ix=resolve_from(p,base,path);
 dnl_ext2_inode_t disk_inode;uint32_t disk_ino=0;int disk_file=0,created_disk=0;
 if(ix==-2&&disk_fs&&path[0]=='/'){
  int search=ext2_check_search(p,path);
  if(search&&search!=-2){unlock_fs(f);return search;}
  int found=dnl_ext2_lookup(disk_fs,path,&disk_inode,&disk_ino)==0;
  if(!found&&(flags&DNL_VFS_O_CREAT)){
   dnl_ext2_inode_t parent;uint32_t parent_ino=0;
   int pr=ext2_parent_for_create(p,path,&parent,&parent_ino);
   if(pr){unlock_fs(f);return pr;}
   int cr=dnl_ext2_create(disk_fs,path,(uint16_t)(mode&~p->mask),
                          p->uid,p->gid,&disk_ino);
   if(cr){unlock_fs(f);return cr;}
   if(dnl_ext2_lookup(disk_fs,path,&disk_inode,&disk_ino)!=0){
    unlock_fs(f);return -5;
   }
   found=1;created_disk=1;
  }
  if(found){
  if((flags&DNL_VFS_O_CREAT)&&(flags&DNL_VFS_O_EXCL)&&!created_disk){unlock_fs(f);return -17;}
  if((disk_inode.mode&0xf000u)==0x4000u){if((flags&3)!=DNL_VFS_O_RDONLY){unlock_fs(f);return -21;}}
  else if((disk_inode.mode&0xf000u)!=0x8000u){unlock_fs(f);return -2;}
  if((flags&DNL_VFS_O_DIRECTORY)&&(disk_inode.mode&0xf000u)!=0x4000u){unlock_fs(f);return -20;}
  if((flags&DNL_VFS_O_TRUNC)&&(flags&3)==DNL_VFS_O_RDONLY){unlock_fs(f);return -22;}
  if(((flags&3)!=DNL_VFS_O_RDONLY|| (flags&DNL_VFS_O_TRUNC))&&!dnl_ext2_writable(disk_fs)){unlock_fs(f);return -30;}
  if(flags&DNL_VFS_O_TRUNC){
   int tr=dnl_ext2_truncate(disk_fs,&disk_inode,disk_ino,0u);
   if(tr){unlock_fs(f);return tr;}
  }
  disk_file=1;
  }
 }
 if(ix==-2&&!disk_file&&(flags&DNL_VFS_O_CREAT))ix=create_node_at(p,base,path,NODE_FILE,mode&~p->mask);
 else if(ix>=0&&(flags&DNL_VFS_O_CREAT)&&(flags&DNL_VFS_O_EXCL)){unlock_fs(f);return -17;}
 if(ix<0&&!disk_file){unlock_fs(f);return ix;}
 node_t *n=disk_file?0:node(ix);
 if(!disk_file&&n->type==NODE_DIR&&(flags&3)!=DNL_VFS_O_RDONLY){unlock_fs(f);return -21;}
 if(!disk_file){
  unsigned need=(flags&3)==DNL_VFS_O_RDONLY?4u:(flags&3)==DNL_VFS_O_WRONLY?2u:6u;
  if(n->type==NODE_DIR)need|=1u;
  if(!mode_allows(p->uid,p->gid,n->uid,n->gid,n->mode,need)){unlock_fs(f);return -13;}
 }else{
  unsigned need=(flags&3)==DNL_VFS_O_RDONLY?4u:(flags&3)==DNL_VFS_O_WRONLY?2u:6u;
  if(!mode_allows(p->uid,p->gid,disk_inode.uid,disk_inode.gid,disk_inode.mode,need)){unlock_fs(f);return -13;}
 }
 if(!disk_file&&(flags&DNL_VFS_O_DIRECTORY)&&n->type!=NODE_DIR){unlock_fs(f);return -20;}
 if(!disk_file&&(flags&DNL_VFS_O_TRUNC)&&n->type==NODE_FILE&&(flags&3)!=DNL_VFS_O_RDONLY)n->size=0;
 int fd=-1,fi=-1;for(int i=3;i<(int)FD_MAX;i++)if(p->fds[i]<0){fd=i;break;}
 for(unsigned i=0;i<FILE_MAX;i++)if(!files[i].used){fi=(int)i;break;}
 if(fd<0||fi<0){unlock_fs(f);return -24;}
 file_t *of=&files[fi];zero(of,sizeof(*of));of->used=1;of->refs=1;of->node=disk_file?0u:(uint16_t)ix;of->flags=flags;
 if(disk_file){of->kind=2;of->ext2_inode=disk_inode;of->ext2_number=disk_ino;}
 of->offset=(flags&DNL_VFS_O_APPEND)?(disk_file?disk_inode.size:n->size):0;
 if(!disk_file){n->open_refs++;}
 p->fds[fd]=(int16_t)fi;p->fd_flags[fd]=flags&DNL_VFS_O_CLOEXEC;unlock_fs(f);return fd;
}
int64_t dnl_vfs_open(uint64_t pid,const char *path,uint32_t flags,uint32_t mode){return dnl_vfs_openat(pid,-100,path,flags,mode);}
int dnl_vfs_close(uint64_t pid,int fd){uint64_t f=lock_fs();proc_fds_t *p=proc(pid);file_t *of=get_file(p,fd);if(!of){unlock_fs(f);return -9;}int i=p->fds[fd];p->fds[fd]=-1;p->fd_flags[fd]=0;file_release(i);unlock_fs(f);return 0;}
int64_t dnl_vfs_ioctl(uint64_t pid,int fd,uint32_t command,void *argument){uint64_t f=lock_fs();file_t *of=get_file(proc(pid),fd);if(!of){unlock_fs(f);return -9;}if(of->kind!=3||!of->device||!of->device->ops||!of->device->ops->control){unlock_fs(f);return -25;}if(((command>>8)&0xffu)=='M'){uint32_t nr=command&0xffu;if((nr==2u||nr==3u||nr==5u||nr==6u||nr==12u||nr==20u||nr==21u||nr==24u||nr==25u)&&(of->flags&3u)==DNL_VFS_O_RDONLY){unlock_fs(f);return -30;}}dnl_device_t *dev=of->device;int result=dev->ops->control(dev,command,argument);unlock_fs(f);return result;}
/* Pipe reads may sleep and retry when empty; regular-file reads advance the
 * shared open-file offset only by the number of bytes actually returned. */
int64_t dnl_vfs_read(uint64_t pid,int fd,void *buf,size_t count){
 if(!buf&&count)return -14;
 if(!count)return 0;
 for(;;){
  uint64_t f=lock_fs();proc_fds_t *p=proc(pid);file_t *of=get_file(p,fd);
  if(!of||((of->kind==1&&of->pipe_end!=0)||(of->kind!=1&&(of->flags&3)==DNL_VFS_O_WRONLY))){unlock_fs(f);return -9;}
  if(of->kind==1){
   pipe_t *q=of->pipe_index<PIPE_MAX?&pipes[of->pipe_index]:0;
   if(!q||!q->used){unlock_fs(f);return -9;}
   uint64_t available=q->head-q->tail;
   if(available){size_t n=count;if(n>available)n=(size_t)available;for(size_t i=0;i<n;i++)((uint8_t*)buf)[i]=q->data[(q->tail+i)&(PIPE_CAPACITY-1u)];q->tail+=n;unlock_fs(f);return (int64_t)n;}
   if(!q->writers){unlock_fs(f);return 0;}
   int nonblock=(of->flags&DNL_VFS_O_NONBLOCK)!=0;unlock_fs(f);if(nonblock)return -11;
   if(scheduler_sleep_ticks(1u)!=0)scheduler_yield();continue;
  }
  if(of->kind==2){int64_t got=dnl_ext2_read(disk_fs,&of->ext2_inode,of->offset,buf,count);if(got>0)of->offset+=(uint64_t)got;unlock_fs(f);return got;}
  if(of->kind==3){dnl_device_t *dev=of->device;if(!dev||!dev->ops||!dev->ops->read){unlock_fs(f);return -9;}int64_t got=dev->ops->read(dev,of->offset,buf,count);if(got>0)of->offset+=(uint64_t)got;unlock_fs(f);return got;}
  node_t *n=node(of->node);if(!n||n->type==NODE_DIR){unlock_fs(f);return -21;}
  if(of->offset>=n->size){unlock_fs(f);return 0;}
  size_t len=count;if(len>n->size-of->offset)len=(size_t)(n->size-of->offset);
  for(size_t i=0;i<len;i++)((uint8_t*)buf)[i]=n->data[of->offset+i];
  of->offset+=len;unlock_fs(f);return (int64_t)len;
 }
}
/* Writes share the open-file offset. RAM files are bounded by DATA_MAX;
 * ext2 regular files allocate direct/single-indirect blocks and can grow. */
int64_t dnl_vfs_write(uint64_t pid,int fd,const void *buf,size_t count){
 if(!buf&&count)return -14;
 if(!count)return 0;
 for(;;){
  uint64_t f=lock_fs();proc_fds_t *p=proc(pid);file_t *of=get_file(p,fd);
  if(!of||((of->kind==1&&of->pipe_end!=1)||(of->kind!=1&&(of->flags&3)==DNL_VFS_O_RDONLY))){unlock_fs(f);return -9;}
  if(of->kind==1){
   pipe_t *q=of->pipe_index<PIPE_MAX?&pipes[of->pipe_index]:0;
   if(!q||!q->used){unlock_fs(f);return -9;}
   if(!q->readers){unlock_fs(f);return -32;}
   uint64_t used=q->head-q->tail,free_space=PIPE_CAPACITY-used;
   if(free_space){size_t n=count;if(n>free_space)n=(size_t)free_space;for(size_t i=0;i<n;i++)q->data[(q->head+i)&(PIPE_CAPACITY-1u)]=((const uint8_t*)buf)[i];q->head+=n;unlock_fs(f);return (int64_t)n;}
   int nonblock=(of->flags&DNL_VFS_O_NONBLOCK)!=0;unlock_fs(f);if(nonblock)return -11;
   if(scheduler_sleep_ticks(1u)!=0)scheduler_yield();continue;
  }
  if(of->kind==2){if(of->flags&DNL_VFS_O_APPEND)of->offset=of->ext2_inode.size;int64_t wrote=dnl_ext2_write(disk_fs,&of->ext2_inode,of->ext2_number,of->offset,buf,count);if(wrote>0)of->offset+=(uint64_t)wrote;unlock_fs(f);return wrote;}
  if(of->kind==3){dnl_device_t *dev=of->device;if(!dev||!dev->ops||!dev->ops->write){unlock_fs(f);return -9;}int64_t wrote=dev->ops->write(dev,of->offset,buf,count);if(wrote>0)of->offset+=(uint64_t)wrote;unlock_fs(f);return wrote;}
  node_t *n=node(of->node);if(!n||n->type==NODE_DIR){unlock_fs(f);return -21;}
  if(of->flags&DNL_VFS_O_APPEND)of->offset=n->size;
  if(of->offset>=DATA_MAX){unlock_fs(f);return -28;}
  if(of->offset>DATA_MAX||count>DATA_MAX-of->offset){unlock_fs(f);return -28;}
  size_t end=(size_t)of->offset+count;
  if(end>n->capacity){size_t capacity=n->capacity?n->capacity:256u;while(capacity<end){if(capacity>DATA_MAX/2u){capacity=DATA_MAX;break;}capacity*=2u;}uint8_t *grown=(uint8_t*)krealloc(n->data,capacity);if(!grown){unlock_fs(f);return -28;}n->data=grown;n->capacity=capacity;}
  if(of->offset>n->size)for(uint64_t i=n->size;i<of->offset;i++)n->data[i]=0;
  for(size_t i=0;i<count;i++)n->data[of->offset+i]=((const uint8_t*)buf)[i];
  of->offset+=count;if(of->offset>n->size)n->size=of->offset;unlock_fs(f);return (int64_t)count;
 }
}
int64_t dnl_vfs_pread(uint64_t pid,int fd,void *buf,size_t count,uint64_t offset){
 if(!buf&&count)return -14;
 if(!count)return 0;
 uint64_t f=lock_fs();file_t *of=get_file(proc(pid),fd);
 if(!of){unlock_fs(f);return -9;}
 if(of->kind==1||(of->flags&3u)==DNL_VFS_O_WRONLY){unlock_fs(f);return -29;}
 int64_t result=0;
 if(of->kind==2)result=dnl_ext2_read(disk_fs,&of->ext2_inode,offset,buf,count);
 else if(of->kind==3){dnl_device_t *dev=of->device;result=dev&&dev->ops&&dev->ops->read?dev->ops->read(dev,offset,buf,count):-9;}
 else{node_t *n=node(of->node);if(!n||n->type==NODE_DIR)result=-21;else if(offset<n->size){size_t length=count;if(length>n->size-offset)length=(size_t)(n->size-offset);for(size_t i=0;i<length;i++)((uint8_t*)buf)[i]=n->data[offset+i];result=(int64_t)length;}}
 unlock_fs(f);return result;
}
int64_t dnl_vfs_pwrite(uint64_t pid,int fd,const void *buf,size_t count,uint64_t offset){
 if(!buf&&count)return -14;
 if(!count)return 0;
 uint64_t f=lock_fs();file_t *of=get_file(proc(pid),fd);
 if(!of){unlock_fs(f);return -9;}
 if(of->kind==1||(of->flags&3u)==DNL_VFS_O_RDONLY){unlock_fs(f);return -29;}
 int64_t result=0;
 if(of->kind==2)result=dnl_ext2_write(disk_fs,&of->ext2_inode,of->ext2_number,offset,buf,count);
 else if(of->kind==3){dnl_device_t *dev=of->device;result=dev&&dev->ops&&dev->ops->write?dev->ops->write(dev,offset,buf,count):-9;}
 else{node_t *n=node(of->node);if(!n||n->type==NODE_DIR)result=-21;else if(offset>DATA_MAX||count>DATA_MAX-offset)result=-28;else{size_t end=(size_t)offset+count;if(end>n->capacity){size_t capacity=n->capacity?n->capacity:256u;while(capacity<end){if(capacity>DATA_MAX/2u){capacity=DATA_MAX;break;}capacity*=2u;}uint8_t *grown=(uint8_t*)krealloc(n->data,capacity);if(!grown)result=-28;else{n->data=grown;n->capacity=capacity;}}if(result==0){if(offset>n->size)for(uint64_t i=n->size;i<offset;i++)n->data[i]=0;for(size_t i=0;i<count;i++)n->data[offset+i]=((const uint8_t*)buf)[i];if(end>n->size)n->size=end;result=(int64_t)count;}}}
 unlock_fs(f);return result;
}
int64_t dnl_vfs_lseek(uint64_t pid,int fd,int64_t off,int whence){uint64_t f=lock_fs();file_t *of=get_file(proc(pid),fd);if(!of){unlock_fs(f);return -9;}if(of->kind==1){unlock_fs(f);return -29;}if(of->kind==3){uint64_t size=of->device&&of->device->ops&&of->device->ops->get_size?of->device->ops->get_size(of->device):0;if(!size||size>INT64_MAX){unlock_fs(f);return -29;}int64_t base=whence==0?0:whence==1?(int64_t)of->offset:whence==2?(int64_t)size:-1;if(base<0||(off<0&&off < -base)||(off>0&&base>INT64_MAX-off)){unlock_fs(f);return -22;}int64_t result=base+off;if(result<0||(uint64_t)result>size){unlock_fs(f);return -22;}of->offset=(uint64_t)result;unlock_fs(f);return result;}node_t *n=of->kind==2?0:node(of->node);int64_t size=of->kind==2?(int64_t)of->ext2_inode.size:(n?(int64_t)n->size:-1);int64_t base=whence==0?0:whence==1?(int64_t)of->offset:whence==2?size:-1;if(base<0||(off<0&&off < -base)||(off>0&&base>INT64_MAX-off)){unlock_fs(f);return -22;}int64_t result=base+off;if(result<0){unlock_fs(f);return -22;}of->offset=(uint64_t)result;unlock_fs(f);return result;}
int dnl_vfs_fstat(uint64_t pid,int fd,dnl_linux_stat_t *s){
 uint64_t f=lock_fs();file_t *of=get_file(proc(pid),fd);int r=-9;
 if(of&&of->kind==1&&s){zero(s,sizeof(*s));s->st_dev=1;s->st_ino=0x80000000u+of->pipe_index;s->st_nlink=1;s->st_mode=0010000|0600;s->st_blksize=PIPE_CAPACITY;r=0;}
 else if(of&&of->kind==2&&s){zero(s,sizeof(*s));s->st_dev=2;s->st_ino=of->ext2_number;s->st_nlink=of->ext2_inode.links;s->st_mode=of->ext2_inode.mode;s->st_uid=of->ext2_inode.uid;s->st_gid=of->ext2_inode.gid;s->st_size=of->ext2_inode.size;s->st_blksize=disk_fs->block_size;s->st_blocks=of->ext2_inode.blocks;r=0;}
 else if(of&&of->kind==3&&s){zero(s,sizeof(*s));s->st_dev=3;s->st_ino=of->device?of->device->id:0;s->st_nlink=1;s->st_mode=0020000|0660;s->st_rdev=of->device?of->device->id:0;s->st_blksize=512;r=0;}
 else if(of)r=stat_fill(node(of->node),s);
 unlock_fs(f);return r;
}
int dnl_vfs_getcwd(uint64_t pid,char *buffer,size_t capacity){
 if(!buffer||!capacity)return -14;
 uint64_t f=lock_fs();proc_fds_t *p=proc(pid);if(!p){unlock_fs(f);return -24;}
 size_t length=slen(p->cwd);if(capacity<=length){unlock_fs(f);return -34;}
 for(size_t i=0;i<=length;i++)buffer[i]=p->cwd[i];
 unlock_fs(f);return (int)(length+1u);
}
int dnl_vfs_chdir(uint64_t pid,const char *path){
 if(!path||!path[0])return -2;
 uint64_t f=lock_fs();proc_fds_t *p=proc(pid);if(!p){unlock_fs(f);return -24;}
 char absolute[256];int result=make_absolute_path(p->cwd,path,absolute);
 if(result){unlock_fs(f);return result;}
 int index=resolve(p,absolute);
 if(index>=0){node_t *n=node(index);if(!n||n->type!=NODE_DIR)result=-20;}
 else if(index==-2&&disk_fs){
  result=ext2_check_search(p,absolute);
  if(!result){dnl_ext2_inode_t inode;uint32_t ino=0;if(dnl_ext2_lookup(disk_fs,absolute,&inode,&ino)!=0)result=-2;
   else if((inode.mode&0xf000u)!=0x4000u)result=-20;
   else if(!mode_allows(p->uid,p->gid,inode.uid,inode.gid,inode.mode,1u))result=-13;}
 }else result=index;
 if(!result){size_t i=0;while(i<sizeof(p->cwd)){p->cwd[i]=absolute[i];if(!absolute[i])break;i++;}if(i==sizeof(p->cwd))result=-36;}
 unlock_fs(f);return result;
}
int dnl_vfs_stat(uint64_t pid,const char *path,dnl_linux_stat_t *s){
 uint64_t f=lock_fs();proc_fds_t *p=proc(pid);char cwd_absolute[256];if(p&&path&&path[0]!='/' ){int cr=make_absolute_path(p->cwd,path,cwd_absolute);if(cr){unlock_fs(f);return cr;}path=cwd_absolute;}int ix=p?resolve(p,path):-24;int r=ix<0?ix:stat_fill(node(ix),s);
 if(r==-2&&path&&s&&slen(path)>5u&&path[0]=='/'&&path[1]=='d'&&path[2]=='e'&&path[3]=='v'&&path[4]=='/'){
  const char *name=path+5;int valid=1;for(size_t k=0;name[k];++k)if(name[k]=='/'||k>DNL_DEVICE_NAME_MAX)valid=0;
  dnl_device_t *dev=valid?dnl_device_find_ref(name):0;
  if(dev){zero(s,sizeof(*s));s->st_dev=3;s->st_ino=dev->id;s->st_nlink=1;s->st_mode=0020000|0660;s->st_rdev=dev->id;s->st_blksize=512;dnl_device_put(dev);r=0;}
 }
 if(r==-2&&disk_fs&&path&&path[0]=='/'&&s){
  int search=ext2_check_search(p,path);
  if(search)r=search;
  dnl_ext2_inode_t in;uint32_t ino=0;
  if(!search&&dnl_ext2_lookup(disk_fs,path,&in,&ino)==0){zero(s,sizeof(*s));s->st_dev=2;s->st_ino=ino;s->st_nlink=in.links;s->st_mode=in.mode;s->st_uid=in.uid;s->st_gid=in.gid;s->st_size=in.size;s->st_blksize=disk_fs->block_size;s->st_blocks=in.blocks;r=0;}}
 unlock_fs(f);return r;
}
int64_t dnl_vfs_getdents64(uint64_t pid,int fd,void *buf,size_t count){if(!buf&&count)return -14;uint64_t f=lock_fs();file_t *of=get_file(proc(pid),fd);if(!of){unlock_fs(f);return -9;}if(of->kind==1){unlock_fs(f);return -20;}if(of->kind==2){proc_fds_t *p=proc(pid);if((of->ext2_inode.mode&0xf000u)!=0x4000u){unlock_fs(f);return -20;}if(!p||!mode_allows(p->uid,p->gid,of->ext2_inode.uid,of->ext2_inode.gid,of->ext2_inode.mode,5u)){unlock_fs(f);return -13;}size_t used=0;uint64_t cur=of->offset;dnl_ext2_dirent_t ent;for(;;){int rr=dnl_ext2_readdir(disk_fs,&of->ext2_inode,cur,&ent);if(rr<0){unlock_fs(f);return used?(int64_t)used:rr;}if(rr==0)break;size_t reclen=(sizeof(linux_dirent64_t)+ent.name_len+1+7)&~(size_t)7;if(reclen>count-used){if(!used){unlock_fs(f);return -22;}break;}linux_dirent64_t *d=(linux_dirent64_t*)((uint8_t*)buf+used);zero(d,reclen);d->ino=ent.inode;d->off=(int64_t)ent.next_offset;d->reclen=(uint16_t)reclen;d->type=ent.file_type;scopy(d->name,ent.name,ent.name_len);used+=reclen;cur=ent.next_offset;}of->offset=cur;unlock_fs(f);return (int64_t)used;}node_t *dir=node(of->node);if(!dir||dir->type!=NODE_DIR){unlock_fs(f);return -20;}proc_fds_t *p=proc(pid);if(!p||!mode_allows(p->uid,p->gid,dir->uid,dir->gid,dir->mode,5u)){unlock_fs(f);return -13;}size_t used=0;uint64_t start_offset=of->offset,ordinal=0;int ix=dir->child;while(ix>=0&&ordinal<start_offset){ix=nodes[ix].next;ordinal++;}while(ix>=0){node_t *n=node(ix);size_t nl=slen(n->name),reclen=(sizeof(linux_dirent64_t)+nl+1+7)&~(size_t)7;if(reclen>count-used){if(!used){unlock_fs(f);return -22;}break;}linux_dirent64_t *d=(linux_dirent64_t*)((uint8_t*)buf+used);zero(d,reclen);d->ino=n->ino;d->off=(int64_t)(ordinal+1);d->reclen=(uint16_t)reclen;d->type=n->type==NODE_DIR?4:8;scopy(d->name,n->name,nl);used+=reclen;ordinal++;ix=n->next;}if(ix<0&&dir->parent==0&&eq(dir->name,"dev")){uint64_t skip=start_offset>ordinal?start_offset-ordinal:0;uint64_t seen=0;for(uint32_t di=0;di<DNL_DEVICE_MAX;di++){dnl_device_t *dev=dnl_device_get_by_index_ref(di);if(!dev)continue;if(dev->device_class!=DNL_DEVICE_CLASS_CHARACTER&&dev->device_class!=DNL_DEVICE_CLASS_BLOCK){dnl_device_put(dev);continue;}if(seen++<skip){dnl_device_put(dev);continue;}size_t nl=slen(dev->name),reclen=(sizeof(linux_dirent64_t)+nl+1+7)&~(size_t)7;if(reclen>count-used){dnl_device_put(dev);if(!used){unlock_fs(f);return -22;}break;}linux_dirent64_t *d=(linux_dirent64_t*)((uint8_t*)buf+used);zero(d,reclen);d->ino=dev->id;d->off=(int64_t)(ordinal+1);d->reclen=(uint16_t)reclen;d->type=dev->device_class==DNL_DEVICE_CLASS_BLOCK?6:2;scopy(d->name,dev->name,nl);used+=reclen;ordinal++;dnl_device_put(dev);}}of->offset=ordinal;unlock_fs(f);return (int64_t)used;}
int dnl_vfs_mkdir(uint64_t pid,const char *path,uint32_t mode){
 uint64_t f=lock_fs();proc_fds_t*p=proc(pid);if(!p){unlock_fs(f);return -24;}
 int r=-2;
 if(disk_fs&&path&&path[0]=='/'){
  dnl_ext2_inode_t parent;uint32_t parent_ino=0;
  int pr=ext2_parent_for_create(p,path,&parent,&parent_ino);
  if(!pr){uint32_t ino=0;r=dnl_ext2_mkdir(disk_fs,path,(uint16_t)(mode&~p->mask),p->uid,p->gid,&ino);}
  else if(pr!=-2){unlock_fs(f);return pr;}
 }
 if(r==-2)r=create_node(p,path,NODE_DIR,mode&~p->mask);
 unlock_fs(f);return r<0?r:0;
}
static int remove_node(uint64_t pid,const char *path,int want_dir){
 uint64_t f=lock_fs();proc_fds_t *p=proc(pid);if(!p){unlock_fs(f);return -24;}
 int parent;char name[NAME_MAX+1];int r=resolve_parent(p,path,&parent,name);
 if(r){unlock_fs(f);return r;}
 node_t *par=node(parent);if(!par||par->type!=NODE_DIR){unlock_fs(f);return -20;}
 if(!mode_allows(p->uid,p->gid,par->uid,par->gid,par->mode,3u)){unlock_fs(f);return -13;}
 int ix=child_find(parent,name);node_t *n=node(ix);if(!n){unlock_fs(f);return -2;}
 if(want_dir&&n->type!=NODE_DIR){unlock_fs(f);return -20;}
 if(!want_dir&&n->type==NODE_DIR){unlock_fs(f);return -21;}
 if(want_dir&&n->child>=0){unlock_fs(f);return -39;}
 /* A sticky directory may only remove entries owned by the caller, the
  * directory owner, or a caller with root credentials. */
 if((par->mode&01000u)&&p->uid!=0u&&p->uid!=par->uid&&p->uid!=n->uid){unlock_fs(f);return -1;}
 int16_t *link=&par->child;while(*link>=0&&*link!=ix)link=&nodes[*link].next;
 if(*link==ix){*link=n->next;}
 n->linked=0;n->parent=-1;n->next=-1;
 if(!n->open_refs){(void)kfree(n->data);zero(n,sizeof(*n));}
 unlock_fs(f);return 0;
}
int dnl_vfs_unlink(uint64_t pid,const char *path){
 int r=remove_node(pid,path,0);if(r!=-2)return r;
 uint64_t f=lock_fs();proc_fds_t*p=proc(pid);
 if(!p||!disk_fs||!path||path[0]!='/'){unlock_fs(f);return r;}
 dnl_ext2_inode_t parent,in;uint32_t parent_ino=0,ino=0;
 int pr=ext2_parent_for_create(p,path,&parent,&parent_ino);
 if(pr){unlock_fs(f);return pr;}
 if(dnl_ext2_lookup(disk_fs,path,&in,&ino)!=0){unlock_fs(f);return -2;}
 if((in.mode&0xf000u)==0x4000u){unlock_fs(f);return -21;}
 if((parent.mode&01000u)&&p->uid!=0u&&p->uid!=parent.uid&&p->uid!=in.uid){unlock_fs(f);return -1;}
 for(unsigned i=0;i<FILE_MAX;i++)
  if(files[i].used&&files[i].kind==2&&files[i].ext2_number==ino){unlock_fs(f);return -16;}
 r=dnl_ext2_unlink(disk_fs,path);unlock_fs(f);return r;
}
int dnl_vfs_rmdir(uint64_t pid,const char *path){
 int r=remove_node(pid,path,1);if(r!=-2)return r;
 uint64_t f=lock_fs();proc_fds_t*p=proc(pid);
 if(!p||!disk_fs||!path||path[0]!='/'){unlock_fs(f);return r;}
 dnl_ext2_inode_t parent,dir;uint32_t parent_ino=0,ino=0;
 int pr=ext2_parent_for_create(p,path,&parent,&parent_ino);
 if(pr){unlock_fs(f);return pr;}
 if(dnl_ext2_lookup(disk_fs,path,&dir,&ino)!=0){unlock_fs(f);return -2;}
 if((dir.mode&0xf000u)!=0x4000u){unlock_fs(f);return -20;}
 if((parent.mode&01000u)&&p->uid!=0u&&p->uid!=parent.uid&&p->uid!=dir.uid){unlock_fs(f);return -1;}
 r=dnl_ext2_rmdir(disk_fs,path);unlock_fs(f);return r;
}

/* chmod changes only permission/special bits and preserves inode type.
 * VFS credentials enforce owner/root authorization before reaching ext2. */
int dnl_vfs_chmod(uint64_t pid,const char *path,uint32_t mode){
 uint64_t f=lock_fs();proc_fds_t *p=proc(pid);int ix=p?resolve(p,path):-24;
 int r=ix<0?ix:0;
 if(!r){
  node_t *n=node(ix);
  if(p->uid!=0u&&p->uid!=n->uid)r=-1;
  else{uint32_t updated=mode&07777u;if(p->uid!=0u&&n->gid!=p->gid)updated&=~02000u;n->mode=updated;}
 }else if(r==-2&&disk_fs&&path&&path[0]=='/'){
  int search=ext2_check_search(p,path);
  if(search){unlock_fs(f);return search;}
  dnl_ext2_inode_t in;uint32_t ino=0;
  if(dnl_ext2_lookup(disk_fs,path,&in,&ino)==0){
   if(p->uid!=0u&&p->uid!=in.uid)r=-1;
   else{uint32_t updated=mode&07777u;if(p->uid!=0u&&in.gid!=p->gid)updated&=~02000u;r=dnl_ext2_chmod(disk_fs,ino,(uint16_t)((in.mode&0xf000u)|updated));}
  }
 }
 unlock_fs(f);return r;
}
int dnl_vfs_fchmod(uint64_t pid,int fd,uint32_t mode){
 uint64_t f=lock_fs();file_t *of=get_file(proc(pid),fd);int r=of?0:-9;
 if(!r&&of->kind==1)r=-22;
 if(!r&&of->kind==2){
  proc_fds_t *p=proc(pid);
  if(!p)r=-24;
  else if(p->uid!=0u&&p->uid!=of->ext2_inode.uid)r=-1;
  else{
   uint32_t updated=mode&07777u;
   if(p->uid!=0u&&of->ext2_inode.gid!=p->gid)updated&=~02000u;
   uint16_t full=(uint16_t)((of->ext2_inode.mode&0xf000u)|updated);
   r=dnl_ext2_chmod(disk_fs,of->ext2_number,full);
   if(!r)of->ext2_inode.mode=full;
  }
 }else if(!r){
  proc_fds_t *p=proc(pid);node_t *n=node(of->node);
  if(!n)r=-9;
  else if(!p)r=-24;
  else if(p->uid!=0u&&p->uid!=n->uid)r=-1;
  else{uint32_t updated=mode&07777u;if(p->uid!=0u&&n->gid!=p->gid)updated&=~02000u;n->mode=updated;}
 }
 unlock_fs(f);return r;
}
uint32_t dnl_vfs_umask(uint64_t pid,uint32_t mask){
 uint64_t f=lock_fs();proc_fds_t *p=proc(pid);uint32_t old=0;
 if(p){old=p->mask;p->mask=(uint16_t)(mask&0777u);}
 unlock_fs(f);return old;
}
int dnl_vfs_statat(uint64_t pid,int dirfd,const char *path,uint32_t flags,dnl_linux_stat_t *s){
 if(flags&~0x1100u)return -22;
 if(!path||!path[0]){
  if(!(flags&0x1000u))return -2;
  return dnl_vfs_fstat(pid,dirfd,s);
 }
 if(dirfd==-100||path[0]=='/')return dnl_vfs_stat(pid,path,s);
 uint64_t f=lock_fs();proc_fds_t*p=proc(pid);file_t*df=get_file(p,dirfd);
 node_t*dn=df&&df->kind==0?node(df->node):0;
 if(!p||!dn||dn->type!=NODE_DIR){unlock_fs(f);return -20;}
 int ix=resolve_from(p,df->node,path);int r=ix<0?ix:stat_fill(node(ix),s);
 unlock_fs(f);return r;
}
int dnl_vfs_fchmodat(uint64_t pid,int dirfd,const char *path,uint32_t mode,uint32_t flags){
 if(flags&~0x100u)return -22;
 if(!path||!path[0])return -2;
 if(dirfd==-100||path[0]=='/')return dnl_vfs_chmod(pid,path,mode);
 uint64_t f=lock_fs();proc_fds_t*p=proc(pid);file_t*df=get_file(p,dirfd);
 node_t*dn=df&&df->kind==0?node(df->node):0;
 if(!p||!dn||dn->type!=NODE_DIR){unlock_fs(f);return -20;}
 int ix=resolve_from(p,df->node,path);int r=ix<0?ix:0;
 if(!r){node_t*n=node(ix);
  if(p->uid!=0u&&p->uid!=n->uid)r=-1;
  else{uint32_t updated=mode&07777u;if(p->uid!=0u&&n->gid!=p->gid)updated&=~02000u;n->mode=updated;}
 }
 unlock_fs(f);return r;
}


/* fork-style descriptor inheritance: both processes reference the same
 * open-file descriptions, so file offsets and pipe endpoints are shared. */
int dnl_vfs_process_clone(uint64_t parent_pid,uint64_t child_pid){
 if(!parent_pid||!child_pid||parent_pid==child_pid)return -1;
 uint64_t f=lock_fs();proc_fds_t *parent=proc(parent_pid),*child=0;
 if(!parent||proc(child_pid)){unlock_fs(f);return -1;}
 for(unsigned i=0;i<PROC_MAX;i++)if(!proc_fds[i].used){child=&proc_fds[i];break;}
 if(!child){unlock_fs(f);return -1;}
 for(unsigned fd=3;fd<FD_MAX;fd++)if(parent->fds[fd]>=0){file_t *of=&files[parent->fds[fd]];if(!of->used||of->refs==255){unlock_fs(f);return -1;}}
 zero(child,sizeof(*child));child->used=1;child->pid=child_pid;child->mask=parent->mask;child->uid=parent->uid;child->gid=parent->gid;for(size_t ci=0;ci<sizeof(child->cwd);ci++)child->cwd[ci]=parent->cwd[ci];
 for(unsigned fd=0;fd<FD_MAX;fd++){child->fds[fd]=parent->fds[fd];child->fd_flags[fd]=parent->fd_flags[fd];if(fd>=3&&child->fds[fd]>=0)files[child->fds[fd]].refs++;}
 unlock_fs(f);return 0;
}

int dnl_vfs_pipe2(uint64_t pid,uint32_t flags,int descriptors[2]){
 if(!descriptors||(flags&~(DNL_VFS_O_NONBLOCK|DNL_VFS_O_CLOEXEC)))return -22;
 uint64_t f=lock_fs();proc_fds_t *p=proc(pid);if(!p){unlock_fs(f);return -24;}
 int fd0=-1,fd1=-1,fi0=-1,fi1=-1,pi=-1;
 for(int i=3;i<(int)FD_MAX;i++)if(p->fds[i]<0){if(fd0<0)fd0=i;else{fd1=i;break;}}
 for(unsigned i=0;i<FILE_MAX;i++)if(!files[i].used){if(fi0<0)fi0=(int)i;else{fi1=(int)i;break;}}
 for(unsigned i=0;i<PIPE_MAX;i++)if(!pipes[i].used){pi=(int)i;break;}
 if(fd0<0||fd1<0||fi0<0||fi1<0||pi<0){unlock_fs(f);return -24;}
 pipe_t *q=&pipes[pi];zero(q,sizeof(*q));q->used=1;q->refs=2;q->readers=1;q->writers=1;
 file_t *rd=&files[fi0],*wr=&files[fi1];zero(rd,sizeof(*rd));zero(wr,sizeof(*wr));
 rd->used=wr->used=1;rd->refs=wr->refs=1;rd->kind=wr->kind=1;
 rd->pipe_index=wr->pipe_index=(uint8_t)pi;rd->pipe_end=0;wr->pipe_end=1;
 rd->flags=DNL_VFS_O_RDONLY|flags;wr->flags=DNL_VFS_O_WRONLY|flags;
 p->fds[fd0]=(int16_t)fi0;p->fds[fd1]=(int16_t)fi1;p->fd_flags[fd0]=p->fd_flags[fd1]=flags&DNL_VFS_O_CLOEXEC;descriptors[0]=fd0;descriptors[1]=fd1;
 unlock_fs(f);return 0;
}
int dnl_vfs_self_test(void){
 static const char payload[]="VFS-OK";
 char copy[sizeof(payload)];
 dnl_linux_stat_t st;
 int64_t fd=dnl_vfs_open(1,"/tmp/vfs-test",DNL_VFS_O_CREAT|DNL_VFS_O_TRUNC|DNL_VFS_O_RDWR,0644u);
 if(fd<3)return -1;
 if(dnl_vfs_write(1,(int)fd,payload,sizeof(payload))!=(int64_t)sizeof(payload)||
    dnl_vfs_lseek(1,(int)fd,0,0)!=0||
    dnl_vfs_read(1,(int)fd,copy,sizeof(copy))!=(int64_t)sizeof(copy))return -2;
 for(size_t i=0;i<sizeof(payload);i++)if(copy[i]!=payload[i])return -3;
 if(dnl_vfs_fstat(1,(int)fd,&st)||st.st_size!=(int64_t)sizeof(payload))return -4;
 if(dnl_vfs_chmod(1,"/tmp/vfs-test",0600u)||
    dnl_vfs_stat(1,"/tmp/vfs-test",&st)||(st.st_mode&07777u)!=0600u)return -5;
 if(dnl_vfs_fchmodat(1,-100,"/tmp/vfs-test",0604u,0)||
    dnl_vfs_statat(1,-100,"/tmp/vfs-test",0,&st)||(st.st_mode&07777u)!=0604u)return -6;
 if(dnl_vfs_fchmod(1,(int)fd,0640u)||
    dnl_vfs_fstat(1,(int)fd,&st)||(st.st_mode&07777u)!=0640u)return -7;
 uint32_t old_mask=dnl_vfs_umask(1,0077u);
 int64_t masked=dnl_vfs_open(1,"/tmp/umask-test",DNL_VFS_O_CREAT|DNL_VFS_O_RDWR,0666u);
 if(masked<3)return -8;
 if(dnl_vfs_fstat(1,(int)masked,&st)||(st.st_mode&07777u)!=0600u)return -9;
 dnl_vfs_umask(1,old_mask);
 if(dnl_vfs_close(1,(int)masked)||dnl_vfs_unlink(1,"/tmp/umask-test"))return -10;
 if(dnl_vfs_process_set_credentials(1,1000u,1000u)!=0)return -11;
 int64_t owned=dnl_vfs_open(1,"/tmp/owned-mode-test",DNL_VFS_O_CREAT|DNL_VFS_O_EXCL|DNL_VFS_O_RDWR,0600u);
 if(owned<3||dnl_vfs_fstat(1,(int)owned,&st)!=0||st.st_uid!=1000u||(st.st_mode&0777u)!=0600u)return -12;
 if(dnl_vfs_process_set_credentials(1,1001u,1001u)!=0)return -13;
 if(dnl_vfs_fchmod(1,(int)owned,0644u)!=-1)return -14;
 if(dnl_vfs_open(1,"/tmp/owned-mode-test",DNL_VFS_O_RDONLY,0u)!=-13)return -15;
 if(dnl_vfs_process_set_credentials(1,1000u,1000u)!=0)return -16;
 if(dnl_vfs_fchmod(1,(int)owned,0640u)!=0)return -17;
 if(dnl_vfs_close(1,(int)owned)!=0)return -18;
 if(dnl_vfs_unlink(1,"/tmp/owned-mode-test")!=0)return -19;
 if(dnl_vfs_process_set_credentials(1,0u,0u)!=0)return -20;
 if(dnl_vfs_close(1,(int)fd)!=0)return -21;
 if(dnl_vfs_mkdir(1,"/tmp/d",0755u)!=0)return -22;
 if(dnl_vfs_rmdir(1,"/tmp/d")!=0)return -23;
 if(dnl_vfs_unlink(1,"/tmp/vfs-test")!=0)return -24;

 /* Exercise heap-backed RAM files beyond the former 16 KiB fixed limit. */
 uint8_t *large=(uint8_t*)kmalloc(32768u);
 if(!large)return -25;
 for(size_t i=0;i<32768u;i++)large[i]=(uint8_t)(i*37u);
 int64_t large_fd=dnl_vfs_open(1,"/tmp/vfs-large",DNL_VFS_O_CREAT|DNL_VFS_O_TRUNC|DNL_VFS_O_RDWR,0600u);
 if(large_fd<3){(void)kfree(large);return -26;}
 if(dnl_vfs_write(1,(int)large_fd,large,32768u)!=32768){(void)kfree(large);return -27;}
 uint8_t probe=0x5au,probe_out=0;
 if(dnl_vfs_pwrite(1,(int)large_fd,&probe,1u,128u)!=1||
    dnl_vfs_pread(1,(int)large_fd,&probe_out,1u,128u)!=1||probe_out!=probe){
  (void)kfree(large);return -28;
 }
 if(dnl_vfs_lseek(1,(int)large_fd,0,0)!=0||
    dnl_vfs_read(1,(int)large_fd,large,32768u)!=32768){
  (void)kfree(large);return -29;
 }
 for(size_t i=0;i<32768u;i++)if(large[i]!=(i==128u?probe:(uint8_t)(i*37u))){
  (void)kfree(large);return -30;
 }
 if(dnl_vfs_close(1,(int)large_fd)||dnl_vfs_unlink(1,"/tmp/vfs-large")){
  (void)kfree(large);return -31;
 }
 (void)kfree(large);

 /* Verify cwd persistence and relative open/stat resolution. */
 if(dnl_vfs_mkdir(1,"/tmp/cwd-test",0755u)!=0||
    dnl_vfs_chdir(1,"/tmp/cwd-test")!=0)return -32;
 char cwd[256];static const char expected_cwd[]="/tmp/cwd-test";
 int cwd_len=dnl_vfs_getcwd(1,cwd,sizeof(cwd));
 if(cwd_len!=(int)sizeof(expected_cwd))return -33;
 for(size_t i=0;i<sizeof(expected_cwd);i++)if(cwd[i]!=expected_cwd[i])return -34;
 int64_t relative=dnl_vfs_open(1,"relative.txt",DNL_VFS_O_CREAT|DNL_VFS_O_RDWR,0600u);
 if(relative<3||dnl_vfs_write(1,(int)relative,payload,sizeof(payload))!=(int64_t)sizeof(payload)||
    dnl_vfs_close(1,(int)relative)!=0||dnl_vfs_stat(1,"relative.txt",&st)!=0)return -35;
 if(dnl_vfs_chdir(1,"..")!=0)return -36;
 static const char expected_parent[]="/tmp";
 cwd_len=dnl_vfs_getcwd(1,cwd,sizeof(cwd));
 if(cwd_len!=(int)sizeof(expected_parent))return -37;
 for(size_t i=0;i<sizeof(expected_parent);i++)if(cwd[i]!=expected_parent[i])return -38;
 if(dnl_vfs_chdir(1,"/")!=0||dnl_vfs_unlink(1,"/tmp/cwd-test/relative.txt")!=0||
    dnl_vfs_rmdir(1,"/tmp/cwd-test")!=0)return -39;
 return 0;
}
static int dup_to_slot(proc_fds_t *p,int oldfd,int start_fd,int cloexec){
 file_t *of=get_file(p,oldfd);if(!of)return -9;
 int ix=p->fds[oldfd];
 if(start_fd<3)start_fd=3;
 for(int fd=start_fd;fd<(int)FD_MAX;fd++){
  if(p->fds[fd]<0){
   if(of->refs>=255u)return -24;
   of->refs++;
   p->fd_flags[fd]=cloexec?DNL_VFS_O_CLOEXEC:0u;
   p->fds[fd]=(int16_t)ix;
   return fd;
  }
 }
 return -24;
}
int dnl_vfs_dup(uint64_t pid,int oldfd){
 uint64_t f=lock_fs();proc_fds_t *p=proc(pid);
 int r=p?dup_to_slot(p,oldfd,3,0):-9;
 unlock_fs(f);return r;
}
int dnl_vfs_dup2(uint64_t pid,int oldfd,int newfd){
 return dnl_vfs_dup3(pid,oldfd,newfd,0u);
}
int dnl_vfs_dup3(uint64_t pid,int oldfd,int newfd,uint32_t flags){
 if(flags&~DNL_VFS_O_CLOEXEC)return -22;
 if(newfd<3||newfd>=(int)FD_MAX)return -9;
 uint64_t f=lock_fs();proc_fds_t *p=proc(pid);
 file_t *of=get_file(p,oldfd);
 if(!of){unlock_fs(f);return -9;}
 if(oldfd==newfd){unlock_fs(f);return newfd;}
 if(p->fds[newfd]>=0){int old_ix=p->fds[newfd];p->fds[newfd]=-1;file_release(old_ix);}
 if(of->refs>=255u){unlock_fs(f);return -24;}
 of->refs++;
 p->fd_flags[newfd]=(flags&DNL_VFS_O_CLOEXEC)?DNL_VFS_O_CLOEXEC:0u;
 p->fds[newfd]=p->fds[oldfd];
 unlock_fs(f);return newfd;
}
int64_t dnl_vfs_fcntl(uint64_t pid,int fd,int cmd,uint64_t arg){
 uint64_t f=lock_fs();proc_fds_t *p=proc(pid);
 file_t *of=get_file(p,fd);
 if(!of){unlock_fs(f);return -9;}
 int64_t r=-22;
 switch(cmd){
  case 0: r=dup_to_slot(p,fd,(int)arg,0);break; /* F_DUPFD */
  case 1030: r=dup_to_slot(p,fd,(int)arg,1);break; /* F_DUPFD_CLOEXEC */
  case 1: r=(p->fd_flags[fd]&DNL_VFS_O_CLOEXEC)?1:0;break; /* F_GETFD */
  case 2: /* F_SETFD */
   if(arg&1u)p->fd_flags[fd]|=DNL_VFS_O_CLOEXEC;else p->fd_flags[fd]&=~DNL_VFS_O_CLOEXEC;
   r=0;break;
  case 3: r=(int64_t)(of->flags&~DNL_VFS_O_CLOEXEC);break; /* F_GETFL */
  case 4: { /* F_SETFL */
   uint32_t mut=(DNL_VFS_O_APPEND|DNL_VFS_O_NONBLOCK);
   of->flags=(of->flags&~mut)|((uint32_t)arg&mut);
   r=0;break;
  }
  default: r=-22;break;
 }
 unlock_fs(f);return r;
}
