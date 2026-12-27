PYTHON ?= python3
BASE_REF ?= origin/main

.PHONY: validate check-release test build package check check-pr release-json clean

validate:
	$(PYTHON) -B tools/validate_plugins.py

check-release:
	$(PYTHON) -B tools/validate_plugins.py --check-release

test:
	$(PYTHON) -B tests/run.py -v

build:
	$(PYTHON) -B tools/build.py

package:
	$(PYTHON) -B tools/package.py

check:
	$(PYTHON) -B tools/check_public_export.py

check-pr:
	$(PYTHON) -B tools/check_pr.py "$(BASE_REF)"

release-json:
	$(PYTHON) -B tools/validate_plugins.py --gen-release

clean:
	rm -rf build
