# Vocalizer para o Speech Dispatcher (Orca) - build, testes, sanitizers, fuzzing
CC ?= gcc
CFLAGS ?= -O2 -fstack-protector-strong -D_FORTIFY_SOURCE=2 -fPIE -pie -Wl,-z,relro,-z,now -Wall -Wno-unused-function -Wno-misleading-indentation -Wno-discarded-qualifiers -Wno-unused-variable -Wno-format-truncation
LIBS = -lpthread -lasound
SRC = src/sd_vocalizer.c src/vzcommon.h src/vzcore.h src/vzapi.h src/vzwire.h src/vzhost.h src/vztext.h

all: build/sd_vocalizer
build/sd_vocalizer: $(SRC)
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ src/sd_vocalizer.c $(LIBS)
asan: $(SRC)
	@mkdir -p build
	$(CC) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -Wno-unused-function -Wno-format-truncation -o build/sd_vocalizer_asan src/sd_vocalizer.c $(LIBS)
tsan: $(SRC)
	@mkdir -p build
	$(CC) -O1 -g -fsanitize=thread -fno-omit-frame-pointer -Wno-unused-function -Wno-format-truncation -o build/sd_vocalizer_tsan src/sd_vocalizer.c $(LIBS)
fuzz: $(SRC) tools/fuzz_ssml.c
	@mkdir -p build
	$(CC) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer -I src -Wno-unused-function -Wno-format-truncation -o build/fuzz_ssml tools/fuzz_ssml.c $(LIBS)
	ASAN_OPTIONS=detect_leaks=1 ./build/fuzz_ssml 300000 1
dist: $(SRC)
	@mkdir -p dist
	python3 tools/amalgamate.py > dist/sd_vocalizer.c
# Os testes que usam a voz precisam de VZ_BASE (pasta com o driver e a voz). Sem ela, sao pulados.
test: all
	cd tests && python3 -W ignore -m unittest discover -v
test-asan: asan
	cd tests && VZ_BIN=../build/sd_vocalizer_asan VZ_SANDBOX=off ASAN_OPTIONS=detect_leaks=0 python3 -W ignore -m unittest discover -v
test-tsan: tsan
	cd tests && VZ_BIN=../build/sd_vocalizer_tsan VZ_SANDBOX=off TSAN_OPTIONS=halt_on_error=0 python3 -W ignore -m unittest discover -v
check:
	cppcheck --enable=warning,performance,portability --inconclusive --std=c11 --suppress=missingIncludeSystem -I src --quiet src/sd_vocalizer.c
clean:
	rm -rf build dist release
.PHONY: all asan tsan fuzz dist test test-asan test-tsan check clean
test-text: $(SRC) tests/text_test.c
	@mkdir -p build
	$(CC) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -I src -Wno-unused-function -Wno-format-truncation -o build/text_test tests/text_test.c $(LIBS)
	./build/text_test
.PHONY: test-text

# Pacote .deb (precisa de dpkg-deb) e pasta de instalacao a partir do fonte (instalar.sh compila dist/sd_vocalizer.c)
VERSION := $(shell sed -n 's/^\#define VZ_VERSION "\(.*\)"/\1/p' src/vzcommon.h)
deb: all
	packaging/build-deb.sh
release: dist
	rm -rf release && mkdir -p release/vocalizer-sd-$(VERSION)
	cp instalar.sh dist/sd_vocalizer.c release/vocalizer-sd-$(VERSION)/
	cp -r idiomas docs scripts release/vocalizer-sd-$(VERSION)/
	tar -C release -czf release/vocalizer-sd-$(VERSION).tgz vocalizer-sd-$(VERSION)
.PHONY: deb release
