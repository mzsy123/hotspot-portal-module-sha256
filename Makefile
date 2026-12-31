# 静态 arm64 单文件，不依赖任何运行时
CC      ?= gcc
CFLAGS  ?= -static -O2 -Wall -Wextra -pthread

portal: portal.c
	$(CC) $(CFLAGS) portal.c -o portal

module: portal
	mkdir -p module/web module/default/assets
	cp -f portal module/portal
	cp -f web/index.html web/admin.html module/web/
	cp -f config.json module/default/
	cp -f secret admin.secret module/default/
	cp -f assets/bg.jpg assets/logo.jpg module/default/assets/

zip: module
	cd module && zip -r ../hotspot-portal-2.0.0.zip .

clean:
	rm -f portal

.PHONY: module zip clean
