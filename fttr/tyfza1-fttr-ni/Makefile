obj-m += tyfza1-fttr-ni.o
tyfza1-fttr-ni-objs := tyfza1_fttr_ni.o

KDIR ?= /root/build/linux-6.18.55

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
