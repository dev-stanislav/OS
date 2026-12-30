.PHONY: all check

all: color

color: color.c
	$(CC) -o $@ $<

check: color
	python3 verify.py
