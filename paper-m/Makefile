all: paper-m.pdf

paper-m.pdf: paper-m.tex refs.bib
	latexmk -pdf -interaction=nonstopmode -halt-on-error paper-m.tex

clean:
	latexmk -C
	rm -f page-*.png

.PHONY: all clean
