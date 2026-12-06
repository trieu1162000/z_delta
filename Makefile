check:
	bash scripts/check_quickstart.sh
	python3 scripts/check_results.py
	python3 -m py_compile module/tools/*.py scripts/*.py

.PHONY: check
