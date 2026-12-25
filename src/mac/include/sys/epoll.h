#pragma once
// macOS stand-in for <sys/epoll.h>: only the event flags that Loop::watch() takes. The loop maps them onto kqueue.
#define EPOLLIN 0x001u
#define EPOLLOUT 0x004u
#define EPOLLERR 0x008u
#define EPOLLHUP 0x010u
