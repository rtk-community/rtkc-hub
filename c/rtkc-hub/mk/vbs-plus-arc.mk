# Vérifier la reprise des phases sur des observations simulées, sans service ni réseau.
.PHONY: vbs-plus-arc-check
check: vbs-plus-arc-check
vbs-plus-arc-check:
	$(MAKE) -C ../../c_port/vbs-plus CC=$(CLANG) BUILD=build/hub-arc OPT="-O1 -g" \
		EXTRA_CFLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all" build/hub-arc/t_demi_arc
	../../c_port/vbs-plus/build/hub-arc/t_demi_arc
