CC ?= cc
CFLAGS ?= -std=gnu11 -Wall -Wextra -Wno-unused-parameter
CPPFLAGS += -I../../src/portal -I. -I../../lib/minIni/src

MININI = ../../lib/minIni/src/minIni.c

# Add new test binaries here (each needs a test_<name>.c and a rule below).
TESTS = test_h264 test_fmp4 test_dns test_http test_fanout test_session test_auth test_pin test_recordings test_api

.PHONY: all run clean

API_SRCS = ../../src/portal/http.c ../../src/portal/auth.c ../../src/portal/pin.c ../../src/portal/recordings.c ../../src/portal/api.c $(MININI)

all: $(TESTS)

test_h264: test_h264.c annexb.h ../../src/portal/h264.c ../../src/portal/h264.h
	$(CC) $(CFLAGS) $(CPPFLAGS) test_h264.c ../../src/portal/h264.c -o $@

test_fmp4: test_fmp4.c annexb.h ../../src/portal/fmp4.c ../../src/portal/fmp4.h ../../src/portal/h264.h ../../src/portal/h264.c
	$(CC) $(CFLAGS) $(CPPFLAGS) test_fmp4.c ../../src/portal/fmp4.c ../../src/portal/h264.c -o $@

test_dns: test_dns.c ../../src/portal/dns.c ../../src/portal/dns.h
	$(CC) $(CFLAGS) $(CPPFLAGS) test_dns.c ../../src/portal/dns.c -o $@

test_http: test_http.c ../../src/portal/http.c ../../src/portal/http.h
	$(CC) $(CFLAGS) $(CPPFLAGS) test_http.c ../../src/portal/http.c -o $@

test_fanout: test_fanout.c ../../src/portal/fanout.c ../../src/portal/fanout.h
	$(CC) $(CFLAGS) $(CPPFLAGS) test_fanout.c ../../src/portal/fanout.c -o $@

test_session: test_session.c ../../src/portal/session.c ../../src/portal/session.h
	$(CC) $(CFLAGS) $(CPPFLAGS) test_session.c ../../src/portal/session.c -o $@

test_auth: test_auth.c ../../src/portal/auth.c ../../src/portal/auth.h
	$(CC) $(CFLAGS) $(CPPFLAGS) test_auth.c ../../src/portal/auth.c -o $@

test_pin: test_pin.c ../../src/portal/pin.c ../../src/portal/pin.h
	$(CC) $(CFLAGS) $(CPPFLAGS) test_pin.c ../../src/portal/pin.c $(MININI) -o $@

test_recordings: test_recordings.c ../../src/portal/recordings.c ../../src/portal/recordings.h
	$(CC) $(CFLAGS) $(CPPFLAGS) test_recordings.c ../../src/portal/recordings.c -o $@

test_api: test_api.c ../../src/portal/api.c ../../src/portal/api.h ../../src/portal/http.c ../../src/portal/auth.c ../../src/portal/pin.c ../../src/portal/pin.h ../../src/portal/recordings.c
	$(CC) $(CFLAGS) $(CPPFLAGS) test_api.c ../../src/portal/http.c ../../src/portal/auth.c ../../src/portal/pin.c ../../src/portal/recordings.c ../../src/portal/api.c $(MININI) -o $@

# Dev aid, not a test: host server for the gallery page and /api (see dev_server.c).
dev_server: dev_server.c $(API_SRCS) ../../src/portal/api.h ../../src/portal/http.h
	$(CC) $(CFLAGS) $(CPPFLAGS) dev_server.c $(API_SRCS) -o $@

run: all
	@set -e; for t in $(TESTS); do ./$$t; done
	ffprobe -v error -count_frames -show_entries stream=codec_name,width,height,nb_read_frames -of compact out_720p.mp4 | grep -qx 'stream|codec_name=h264|width=1280|height=720|nb_read_frames=60'
	ffprobe -v error -count_frames -show_entries stream=codec_name,width,height,nb_read_frames -of compact out_1080p.mp4 | grep -qx 'stream|codec_name=h264|width=1920|height=1080|nb_read_frames=30'

clean:
	rm -f $(TESTS) dev_server out_*.mp4
