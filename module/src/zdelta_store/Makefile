obj-m += zdelta_store.o

KDIR ?= /home/ngerr/workspace/zram-reuse/build/kernel-build

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
