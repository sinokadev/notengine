.DEFAULT_GOAL := all
.PHONY: all docs format cloc setting physics setting-physics

docs:
	cd docs && doxygen Doxyfile

format:
	@if [ -n "$$FORMAT_FILES" ]; then \
		printf '%s\n' "$$FORMAT_FILES" | while IFS= read -r file; do \
			[ -z "$$file" ] || clang-format -i "$$file" || exit $$?; \
		done; \
	else \
		git diff --name-only -z --diff-filter=ACMR HEAD -- demo src include/knot shaders tests | xargs -0 -r clang-format -i; \
	fi

all:
	cmake --build --preset ninja-release-all

physics:
	cmake --build --preset ninja-release-physics

setting:
	cmake --preset ninja-release

setting-physics:
	cmake --preset ninja-release-physics

cloc:
	cloc --include-ext=cpp,h,frag,vert --force-lang="C++",frag --force-lang="C++",vert ./src ./include/knot ./shaders