# SPDX-License-Identifier: GPL-2.0

ifeq ($(CONFIG_ARCH_WAIPIO), y)
DTC_INCLUDE += \
	$(srctree)/../sm8450-modules/qcom/opensource/audio-kernel/include \
	$(srctree)/../sm8450-modules/qcom/opensource/camera-kernel \
	$(srctree)/../sm8450-modules/qcom/opensource/synx-kernel
endif

# add-overlay defines the target with following naming convention:
# <base>-<board>-dtbs = base.dtb board.dtbo
#
# Combined dtb target is also generated using the fdt_overlay tool.
# dtb-y += <base>-<board>.dtb

add-overlays = $(foreach o,$1,$(foreach b,$2,$(eval $(basename $b)-$(basename $o)-dtbs = $b $o) $(basename $b)-$(basename $o).dtb))

# sun-dtb-y is list of DTBs to install when doing non-overlay build
# sun-overlays-dtb-y is list of DTBs and DTBOs to install when doing overlay-supported build
# see DTB_TYPES from scripts/Makefile.dtbinst and install_dtbs from build.config.msm.common
#

ifneq ($(CONFIG_ARCH_QTI_VM), y)

SUN_BASE_DTB += sun.dtb sun-v2.dtb sun-tp.dtb sun-tp-v2.dtb
SUN_APQ_BASE_DTB += sunp.dtb sunp-v2.dtb sunp-tp.dtb sunp-tp-v2.dtb

SUN_BOARDS += \
		sun-mtp-3.5mm-kiwi-v8-overlay.dtbo \
		sun-mtp-3.5mm-overlay.dtbo \
		sun-mtp-kiwi-overlay.dtbo \
		sun-mtp-kiwi-v8-overlay.dtbo \
		sun-mtp-nfc-overlay.dtbo \
		sun-mtp-overlay.dtbo \
		sun-mtp-qmp1000-overlay.dtbo \
		sun-mtp-qmp1000-v8-overlay.dtbo \
		sun-mtp-v8-overlay.dtbo \
		sun-cdp-kiwi-overlay.dtbo \
		sun-cdp-kiwi-v8-overlay.dtbo \
		sun-cdp-nfc-overlay.dtbo \
		sun-cdp-no-display-overlay.dtbo \
		sun-cdp-overlay.dtbo \
		sun-cdp-v8-overlay.dtbo \
		sun-qrd-sku1-overlay.dtbo \
		sun-qrd-sku1-v8-overlay.dtbo \
		sun-qrd-sku2-v8-overlay.dtbo \
		sun-rcm-kiwi-overlay.dtbo \
		sun-rcm-kiwi-v8-overlay.dtbo \
		sun-rcm-overlay.dtbo \
		sun-rcm-v8-overlay.dtbo \
		sun-atp-overlay.dtbo \
		sunp-hdk-overlay.dtbo

NOAPQ_SUN_BOARDS += \
		 sun-rumi-overlay.dtbo

sun-dtb-$(CONFIG_ARCH_SUN) += \
	$(call add-overlays, $(SUN_BOARDS) $(NOAPQ_SUN_BOARDS),$(SUN_BASE_DTB))\
	$(call add-overlays, $(SUN_BOARDS) $(APQ_SUN_BOARDS),$(SUN_APQ_BASE_DTB))
sun-overlays-dtb-$(CONFIG_ARCH_SUN) += $(SUN_BOARDS) $(NOAPQ_SUN_BOARDS) $(SUN_BASE_DTB) $(SUN_APQ_BASE_DTB)

TUNA_BASE_DTB += tuna.dtb tuna7.dtb
TUNA_APQ_BASE_DTB += tunap.dtb
TUNA_BOARDS += \
		tuna-atp-overlay.dtbo \
		tuna-cdp-overlay.dtbo \
		tuna-mtp-kiwi-harmonium-overlay.dtbo \
		tuna-mtp-kiwi-overlay.dtbo \
		tuna-mtp-nfc-overlay.dtbo \
		tuna-mtp-overlay.dtbo \
		tuna-mtp-qmp1000-overlay.dtbo \
		tuna-mtp-kiwi-pmd802x-overlay.dtbo \
		tuna-qrd-overlay.dtbo \
		tuna-rcm-kiwi-overlay.dtbo \
		tuna-rcm-overlay.dtbo

NOAPQ_TUNA_BOARDS += \
		tuna-rumi-overlay.dtbo

sun-dtb-$(CONFIG_ARCH_TUNA) +=  \
        $(call add-overlays, $(TUNA_BOARDS) $(NOAPQ_TUNA_BOARDS),$(TUNA_BASE_DTB)) \
	$(call add-overlays, $(TUNA_BOARDS) $(APQ_TUNA_BOARDS),$(TUNA_APQ_BASE_DTB))
sun-overlays-dtb-$(CONFIG_ARCH_TUNA) += $(TUNA_BOARDS) $(NOAPQ_TUNA_BOARDS) $(TUNA_BASE_DTB) $(TUNA_APQ_BASE_DTB)
dtb-y += $(sun-dtb-y)

ifeq ($(CONFIG_ARCH_KERA_LE), y)

KERA_BASE_DTB += kera.dtb kera-iot.dtb kera-qmb.dtb
KERA_APQ_BASE_DTB += kerap.dtb kerap-iot.dtb kerap-qna.dtb
KERA_BOARDS += \
		kera-atp-overlay.dtbo \
		kera-mtp-qca6750-ufs4-overlay.dtbo \
		kera-mtp-qca6750-ufs3-overlay.dtbo \
		kera-mtp-qca6750-qmp1000-overlay.dtbo \
		kera-mtp-wcn7750-qmp1000-overlay.dtbo \
		kera-mtp-wcn7750-ufs4-overlay.dtbo \
		kera-mtp-wcn7750-ufs3-overlay.dtbo \
		kera-cdp-qca6750-ufs2-overlay.dtbo \
		kera-cdp-qca6750-ufs3-overlay.dtbo \
		kera-cdp-qca6750-ufs4-overlay.dtbo \
		kera-iot-cdp-qca6750-ufs4-overlay.dtbo \
		kera-cdp-qca6750-ufs4-slt-overlay.dtbo \
		kera-cdp-emmc-overlay.dtbo \
		kera-qrd-wcn7750-ufs4-overlay.dtbo \
		kera-qrd-wcn7750-ufs2-overlay.dtbo \
		kera-qrd-wcn7750-ufs3-overlay.dtbo \
		kera-qrd-qca6750-ufs2-overlay.dtbo \
		kera-rcm-qca6750-ufs4-overlay.dtbo \
		kera-rcm-qca6750-ufs2-overlay.dtbo \
		kera-rcm-qca6750-ufs3-overlay.dtbo \
		kera-rcm-wcn7750-ufs2-overlay.dtbo \
		kera-rcm-wcn7750-ufs3-overlay.dtbo \
		kera-rcm-wcn7750-ufs4-overlay.dtbo \
		kera-rcm-wcn7750-emmc-overlay.dtbo \
		kera-rcm-wcn7750-ufs3-no-display-overlay.dtbo \
		kera-rcm-wcn7750-ufs4-no-display-overlay.dtbo \
		kera-rcm-wcn7750-emmc-no-display-overlay.dtbo \
		kera-idp-emmc-overlay.dtbo \
		kera-idp-ufs3-overlay.dtbo \
		kera-evk-emmc-overlay.dtbo \
		kera-evk-emmc-hdmiearc-dmic-overlay.dtbo \
		kera-evk-emmc-hdmiearc-hat-overlay.dtbo \
		kera-evk-emmc-lt9611uxd-dmic-overlay.dtbo \
		kera-evk-emmc-lt9611uxd-hat-overlay.dtbo \
		kera-evk-emmc-wcd9378-dmic-overlay.dtbo \
		kera-evk-emmc-wcd9378-hat-overlay.dtbo

NOAPQ_KERA_BOARDS += \
		kera-rumi-overlay.dtbo

else

KERA_BASE_DTB += kera.dtb kera-iot.dtb kera-qmb.dtb
KERA_APQ_BASE_DTB += kerap.dtb kerap-iot.dtb kerap-qna.dtb
KERA_BOARDS += \
		kera-atp-overlay.dtbo \
		kera-mtp-qca6750-ufs4-overlay.dtbo \
		kera-mtp-qca6750-ufs3-overlay.dtbo \
		kera-mtp-qca6750-qmp1000-overlay.dtbo \
		kera-mtp-wcn7750-qmp1000-overlay.dtbo \
		kera-mtp-wcn7750-ufs4-overlay.dtbo \
		kera-mtp-wcn7750-ufs3-overlay.dtbo \
		kera-cdp-qca6750-ufs2-overlay.dtbo \
		kera-cdp-qca6750-ufs3-overlay.dtbo \
		kera-cdp-qca6750-ufs4-overlay.dtbo \
		kera-iot-cdp-qca6750-ufs4-overlay.dtbo \
		kera-cdp-qca6750-ufs4-slt-overlay.dtbo \
		kera-cdp-emmc-overlay.dtbo \
		kera-qrd-wcn7750-ufs4-overlay.dtbo \
		kera-qrd-wcn7750-ufs2-overlay.dtbo \
		kera-qrd-wcn7750-ufs3-overlay.dtbo \
		kera-qrd-qca6750-ufs2-overlay.dtbo \
		kera-rcm-qca6750-ufs4-overlay.dtbo \
		kera-rcm-qca6750-ufs2-overlay.dtbo \
		kera-rcm-qca6750-ufs3-overlay.dtbo \
		kera-rcm-wcn7750-ufs2-overlay.dtbo \
		kera-rcm-wcn7750-ufs3-overlay.dtbo \
		kera-rcm-wcn7750-ufs4-overlay.dtbo \
		kera-rcm-wcn7750-emmc-overlay.dtbo \
		kera-rcm-wcn7750-ufs3-no-display-overlay.dtbo \
		kera-rcm-wcn7750-ufs4-no-display-overlay.dtbo \
		kera-rcm-wcn7750-emmc-no-display-overlay.dtbo \
		kera-idp-emmc-overlay.dtbo \
		kera-idp-ufs3-overlay.dtbo \
		kera-evk-emmc-overlay.dtbo \
		kera-evk-emmc-hdmiearc-dmic-overlay.dtbo \
		kera-evk-emmc-hdmiearc-hat-overlay.dtbo \
		kera-evk-emmc-lt9611uxd-dmic-overlay.dtbo \
		kera-evk-emmc-lt9611uxd-hat-overlay.dtbo \
		kera-evk-emmc-wcd9378-dmic-overlay.dtbo \
		kera-evk-emmc-wcd9378-hat-overlay.dtbo

NOAPQ_KERA_BOARDS += \
		kera-rumi-overlay.dtbo

endif

sun-dtb-$(CONFIG_ARCH_KERA) +=  \
	$(call add-overlays, $(KERA_BOARDS) $(NOAPQ_KERA_BOARDS),$(KERA_BASE_DTB)) \
	$(call add-overlays, $(KERA_BOARDS) $(APQ_KERA_BOARDS),$(KERA_APQ_BASE_DTB))
sun-overlays-dtb-$(CONFIG_ARCH_KERA) += $(KERA_BOARDS) $(NOAPQ_KERA_BOARDS) $(KERA_BASE_DTB) $(KERA_APQ_BASE_DTB)

dtb-y += $(sun-dtb-y)

QCS610_BASE_DTB += qcs610.dtb

QCS610_BOARDS += \
		 qcs610-iot-overlay.dtbo \
		 qcs610-ipc-overlay.dtbo \
		 qcs610-opk-overlay.dtbo

qcs610-dtb-$(CONFIG_ARCH_SM6150) += \
        $(call add-overlays, $(QCS610_BOARDS),$(QCS610_BASE_DTB))
qcs610-overlays-dtb-$(CONFIG_ARCH_SM6150) += $(QCS610_BOARDS) $(QCS610_BASE_DTB)
dtb-y += $(qcs610-dtb-y)

PINEAPPLE_BASE_DTB += pineapple.dtb pineapple-v2.dtb
PINEAPPLE_APQ_BASE_DTB += pineapplep.dtb pineapplep-v2.dtb

PINEAPPLE_BOARDS += \
		 pineapple-mtp-overlay.dtbo \
		 pineapple-mtp-nfc-overlay.dtbo \
		 pineapple-cdp-overlay.dtbo \
		 pineapple-cdp-nfc-overlay.dtbo \
		 pineapple-qrd-overlay.dtbo \
		 pineapple-qrd-sku2-overlay.dtbo \
		 pineapple-rcm-overlay.dtbo \
		 pineapple-atp-overlay.dtbo

NOAPQ_PINEAPPLE_BOARDS += \
		 pineapple-rumi-overlay.dtbo

pineapple-dtb-$(CONFIG_ARCH_PINEAPPLE) += \
	$(call add-overlays, $(PINEAPPLE_BOARDS) $(NOAPQ_PINEAPPLE_BOARDS),$(PINEAPPLE_BASE_DTB))\
	$(call add-overlays, $(PINEAPPLE_BOARDS) $(APQ_PINEAPPLE_BOARDS),$(PINEAPPLE_APQ_BASE_DTB))
pineapple-overlays-dtb-$(CONFIG_ARCH_PINEAPPLE) += $(PINEAPPLE_BOARDS) $(NOAPQ_PINEAPPLE_BOARDS) $(PINEAPPLE_BASE_DTB) $(PINEAPPLE_APQ_BASE_DTB)
dtb-y += $(pineapple-dtb-y)

PARROT_BASE_DTB += parrot.dtb parrotp.dtb parrot-sg.dtb parrotp-sg.dtb parrot-lite.dtb
PARROT_4GB_BASE_DTB += parrot-4gb.dtb

PARROT_BOARDS += \
		 parrot-rumi-overlay.dtbo \
		 parrot-atp-overlay.dtbo \
		 parrot-idp-overlay.dtbo \
		 parrot-idp-wcn3990-overlay.dtbo \
		 parrot-idp-wcn3990-amoled-rcm-overlay.dtbo \
		 parrot-idp-wcn6750-amoled-rcm-overlay.dtbo \
		 parrot-idp-wcn6750-amoled-overlay.dtbo \
		 parrot-idp-nopmi-overlay.dtbo \
		 parrot-idp-pm8350b-overlay.dtbo \
		 parrot-qrd-overlay.dtbo \
		 parrot-qrd-wcn6750-overlay.dtbo \
		 parrot-qrd-nopmi-overlay.dtbo   \
		 parrot-qrd-pm8350b-overlay.dtbo \
		 parrot-idp-wcn6755-overlay.dtbo \
		 parrot-idp-wcn6755-amoled-rcm-overlay.dtbo \
		 parrot-qrd-wcn6755-overlay.dtbo \
		 parrot-idp-wcn6755-pm8350b-overlay.dtbo \
		 parrot-idp-wcn6755-nopmi-overlay.dtbo

PARROT_4GB_BOARDS += \
		 parrot-idp-4gb-overlay.dtbo \
		 parrot-idp-wcn3990-4gb-overlay.dtbo \
		 parrot-idp-wcn3990-amoled-rcm-4gb-overlay.dtbo \
		 parrot-idp-wcn6750-amoled-rcm-4gb-overlay.dtbo \
		 parrot-idp-wcn6750-amoled-4gb-overlay.dtbo \
		 parrot-qrd-4gb-overlay.dtbo \
		 parrot-qrd-wcn6750-4gb-overlay.dtbo \


parrot-dtb-$(CONFIG_ARCH_PARROT) += \
	$(call add-overlays, $(PARROT_BOARDS),$(PARROT_BASE_DTB)) \
	$(call add-overlays, $(PARROT_4GB_BOARDS),$(PARROT_4GB_BASE_DTB))
parrot-overlays-dtb-$(CONFIG_ARCH_PARROT) += $(PARROT_BOARDS) $(PARROT_BASE_DTB) $(PARROT_4GB_BOARDS) $(PARROT_4GB_BASE_DTB)
dtb-y += $(parrot-dtb-y)

RAVELIN_BASE_DTB += ravelin.dtb ravelinp.dtb ravelin-sg.dtb ravelinp-sg.dtb montague.dtb montaguep.dtb montague-qmb.dtb montague-cqm-fp1.dtb montague-cqm-fp2.dtb montague-cqm-fp3.dtb montague-cqs-fp1.dtb montague-cqs-fp2.dtb montague-cqs-fp3.dtb
RAVELIN_4GB_BASE_DTB += ravelin-4gb.dtb ravelinp-4gb.dtb ravelin-sg.dtb ravelinp-sg.dtb montague-4gb.dtb montaguep-4gb.dtb

RAVELIN_BOARDS += \
		 ravelin-rumi-overlay.dtbo \
		 ravelin-atp-overlay.dtbo \
		 ravelin-idp-overlay.dtbo \
		 ravelin-idp-wcn3950-amoled-rcm-overlay.dtbo \
		 ravelin-qrd-overlay.dtbo \
		 montague-rumi-overlay.dtbo \
		 montague-hsp-overlay.dtbo \
		 montague-rcm-overlay.dtbo \
		 montague-wsa-overlay.dtbo \
		 montague-wsd-overlay.dtbo \
		 montague-idp-qps615-overlay.dtbo \
		 montague-adrastea-overlay.dtbo \
		 montague-apache-overlay.dtbo

RAVELIN_4GB_BOARDS += \
		 ravelin-idp-wcn3988-4gb-overlay.dtbo \
		 ravelin-qrd-4gb-overlay.dtbo \
		 montague-moselle-overlay.dtbo

parrot-dtb-$(CONFIG_ARCH_RAVELIN) += \
	$(call add-overlays, $(RAVELIN_BOARDS),$(RAVELIN_BASE_DTB)) \
	$(call add-overlays, $(RAVELIN_4GB_BOARDS),$(RAVELIN_4GB_BASE_DTB))
parrot-overlays-dtb-$(CONFIG_ARCH_RAVELIN) += $(RAVELIN_BOARDS) $(RAVELIN_BASE_DTB) $(RAVELIN_4GB_BOARDS) $(RAVELIN_4GB_BASE_DTB)
dtb-y += $(parrot-dtb-y)

WAIPIO_BASE_DTB += waipio.dtb waipio-v2.dtb
WAIPIO_BOARDS += cupid-sm8450-pm8008-overlay.dtbo zeus-sm8450-pm8008-overlay.dtbo
# DoraCore: optional cupid display overclock variants (see the mayfly ones)
WAIPIO_BOARDS += cupid-sm8450-pm8008-overlay-oc144.dtbo cupid-sm8450-pm8008-overlay-ocall.dtbo

waipio-dtb-$(CONFIG_ARCH_WAIPIO) += \
	$(call add-overlays, $(WAIPIO_BOARDS),$(WAIPIO_BASE_DTB))

# DoraCore: optional Adreno 730 undervolt + overclock variant of
# waipio-v2.dtb (retail SM8450), see the cape ones below.
WAIPIO_GPU_DTB += waipio-v2-gpu-uvoc.dtb

waipio-dtb-$(CONFIG_ARCH_WAIPIO) += $(WAIPIO_GPU_DTB) \
	$(call add-overlays, cupid-sm8450-pm8008-overlay.dtbo,$(WAIPIO_GPU_DTB))
dtb-y += $(waipio-dtb-y)

CAPE_BASE_DTB += cape.dtb cape-v2.dtb capep.dtb

CAPE_BOARDS += \
		diting-sm8475-pm8008-overlay.dtbo \
		mayfly-sm8475-pm8008-overlay.dtbo \
		mayfly-sm8475-pm8008-overlay-oc144.dtbo \
		mayfly-sm8475-pm8008-overlay-ocall.dtbo \
		mondrian-sm8475-pm8008-overlay.dtbo \
		thor-sm8475-pm8008-overlay.dtbo \
		unicorn-sm8475-pm8008-overlay.dtbo \
		zizhan-sm8475-pm8008-overlay.dtbo

cape-dtb-$(CONFIG_ARCH_CAPE) += \
	$(call add-overlays, $(CAPE_BOARDS),$(CAPE_BASE_DTB))

# DoraCore: optional Adreno 730 undervolt / overclock variants of cape.dtb,
# packed as separate dtb images; combined with the mayfly overlay so the
# build checks that it still applies to them.
CAPE_GPU_DTB += cape-gpu-uv.dtb cape-gpu-oc.dtb cape-gpu-uvoc.dtb

cape-dtb-$(CONFIG_ARCH_CAPE) += $(CAPE_GPU_DTB) \
	$(call add-overlays, mayfly-sm8475-pm8008-overlay.dtbo,$(CAPE_GPU_DTB))
dtb-y += $(cape-dtb-y)

UKEE_BASE_DTB += ukee.dtb
UKEE_BOARDS += marble-sm7475-pm8008-overlay.dtbo

ukee-dtb-$(CONFIG_ARCH_CAPE) += \
	$(call add-overlays, $(UKEE_BOARDS),$(UKEE_BASE_DTB))

# DoraCore: optional Adreno 725 undervolt / overclock variants of ukee.dtb,
# see the cape ones above.
UKEE_GPU_DTB += ukee-gpu-uv.dtb ukee-gpu-uvoc.dtb ukee-gpu-perf.dtb ukee-gpu-save.dtb

ukee-dtb-$(CONFIG_ARCH_CAPE) += $(UKEE_GPU_DTB) \
	$(call add-overlays, marble-sm7475-pm8008-overlay.dtbo,$(UKEE_GPU_DTB))
dtb-y += $(ukee-dtb-y)

endif

ifeq ($(CONFIG_ARCH_PINEAPPLE), y)
ifeq ($(CONFIG_ARCH_QTI_VM), y)
pineapple_tuivm-dtb-$(CONFIG_ARCH_QTI_VM) += pineapple-vm-rumi.dtb \
				pineapple-vm-mtp.dtb \
				pineapple-vm-cdp.dtb \
				pineapple-vm-qrd.dtb \
				pineapple-vm-rcm.dtb \
				pineapple-oemvm-cdp.dtb \
				pineapple-oemvm-mtp.dtb \
				pineapple-oemvm-qrd.dtb \
				pineapple-oemvm-rumi.dtb \
				pineapple-oemvm-rcm.dtb
dtb-y += $(pineapple_tuivm-dtb-y)

endif
endif

ifeq ($(CONFIG_ARCH_SDXKOVA), y)
sdxkova-dtb-$(CONFIG_ARCH_SDXKOVA) += sdxkova-idp-cpe.dtb \
				sdxkova-idp-mbb.dtb \
				sdxkova-idp-m2.dtb

sdxkova-cpe-wkk-dtb-$(CONFIG_ARCH_SDXKOVA) += sdxkova-idp-cpe.dtb

dtb-y += $($(MSM_ARCH)-dtb-y)

endif

ifeq ($(CONFIG_ARCH_SUN), y)
ifeq ($(CONFIG_ARCH_QTI_VM), y)
sun_tuivm-dtb-$(CONFIG_ARCH_QTI_VM) += sun-vm-rumi.dtb \
				sun-vm-mtp.dtb \
				sun-vm-mtp-v8.dtb \
				sun-vm-cdp.dtb \
				sun-vm-qrd.dtb \
				sun-vm-rcm.dtb \
				sunp-vm-hdk.dtb \
				sun-oemvm-rumi.dtb \
				sun-oemvm-mtp.dtb \
				sun-oemvm-mtp-v8.dtb \
				sun-oemvm-cdp.dtb \
				sun-oemvm-qrd.dtb \
				sun-oemvm-rcm.dtb \
				sunp-oemvm-hdk.dtb
dtb-y += $(sun_tuivm-dtb-y)

endif
endif

ifeq ($(CONFIG_ARCH_TUNA), y)
ifeq ($(CONFIG_ARCH_QTI_VM), y)
tuna_tuivm-dtb-$(CONFIG_ARCH_QTI_VM) += tuna-vm-rumi.dtb \
				tuna-vm-atp.dtb \
				tuna-vm-cdp.dtb \
				tuna-vm-mtp.dtb \
				tuna-vm-mtp-kiwi.dtb \
				tuna-vm-mtp-qmp1000.dtb \
				tuna-vm-qrd.dtb \
				tuna-vm-rcm.dtb \
				tuna-vm-rcm-kiwi.dtb \
				tunap-vm.dtb \
				tuna7-vm.dtb \
				tuna-oemvm-rumi.dtb \
				tuna-oemvm-atp.dtb \
				tuna-oemvm-cdp.dtb \
				tuna-oemvm-mtp.dtb \
				tuna-oemvm-mtp-kiwi.dtb \
				tuna-oemvm-mtp-qmp1000.dtb \
				tuna-oemvm-qrd.dtb \
				tuna-oemvm-rcm.dtb \
				tuna-oemvm-rcm-kiwi.dtb \
				tunap-oemvm.dtb \
				tuna7-oemvm.dtb
dtb-y += $(tuna_tuivm-dtb-y)
endif
endif

ifeq ($(CONFIG_ARCH_KERA), y)
ifeq ($(CONFIG_ARCH_QTI_VM), y)
kera_tuivm-dtb-$(CONFIG_ARCH_QTI_VM) += kera-vm-rumi.dtb \
				kera-vm-atp.dtb \
				kera-vm-cdp-qca6750.dtb \
				kera-vm-mtp-qca6750.dtb \
				kera-vm-mtp-wcn7750.dtb \
				kera-vm-qrd-wcn7750.dtb \
				kera-vm-rcm-qca6750.dtb \
				kera-vm-rcm-wcn7750.dtb \
				kera-oemvm-rumi.dtb \
				kera-oemvm-atp.dtb \
				kera-oemvm-cdp-qca6750.dtb \
				kera-oemvm-mtp-qca6750.dtb \
				kera-oemvm-mtp-wcn7750.dtb \
				kera-oemvm-qrd-wcn7750.dtb \
				kera-oemvm-rcm-qca6750.dtb \
				kera-oemvm-rcm-wcn7750.dtb
dtb-y += $(kera_tuivm-dtb-y)
endif
endif

MONACO_BASE_DTB += monaco.dtb monacop.dtb

MONACO_BOARDS += \
        monaco-idp-v1-overlay.dtbo \
        monaco-standalone-idp-v1-overlay.dtbo \
        monaco-idp-v2-overlay.dtbo \
        monaco-standalone-idp-v2-overlay.dtbo \
        monaco-idp-v3-overlay.dtbo \
        monaco-standalone-idp-v3-overlay.dtbo \
        monaco-idp-v1.1-overlay.dtbo \
        monaco-wdp-v1-overlay.dtbo \
        monaco-wdp-v1.1-overlay.dtbo \
        monaco-standalone-wdp-v1-overlay.dtbo \
        monaco-atp-v1-overlay.dtbo \
        monaco-standalone-atp-v1-overlay.dtbo

monaco-dtb-$(CONFIG_ARCH_MONACO) += \
        $(call add-overlays, $(MONACO_BOARDS) ,$(MONACO_BASE_DTB))
monaco-overlays-dtb-$(CONFIG_ARCH_MONACO) += $(MONACO_BOARDS) $(MONACO_BASE_DTB)
dtb-y += $(monaco-dtb-y)

ifeq ($(CONFIG_ARCH_PARROT), y)
ifeq ($(CONFIG_ARCH_QTI_VM), y)
parrot_tuivm-dtb-$(CONFIG_ARCH_QTI_VM) += parrot-vm-rumi.dtb \
			parrot-vm-atp.dtb \
			parrot-vm-idp.dtb \
			parrot-vm-idp-wcn3990.dtb \
			parrot-vm-idp-wcn3990-amoled-rcm.dtb \
			parrot-vm-idp-wcn6750-amoled.dtb \
			parrot-vm-idp-wcn6750-amoled-rcm.dtb \
			parrot-vm-qrd.dtb \
			parrot-vm-qrd-wcn6750.dtb

dtb-y += $(parrot_tuivm-dtb-y)

endif
endif

ifeq ($(CONFIG_ARCH_RAVELIN), y)
ifeq ($(CONFIG_ARCH_QTI_VM), y)
parrot_tuivm-dtb-$(CONFIG_ARCH_QTI_VM) +=  ravelin-vm-rumi.dtb \
			ravelin-vm-atp.dtb \
			ravelin-vm-idp.dtb \
			ravelin-vm-idp-wcn3988.dtb \
			ravelin-vm-idp-wcn3950-amoled-rcm.dtb \
			ravelin-vm-qrd.dtb \
			montague-vm-hsp.dtb \
			montague-vm-moselle.dtb

dtb-y += $(parrot_tuivm-dtb-y)

endif
endif

always-y        := $(dtb-y)
subdir-y        := $(dts-dirs)
ifneq ($(CONFIG_ARCH_WAIPIO), y)
subdir-y        += audio bt camera data display dsp eSE graphics mm mmrm mm-sys nfc synx video wlan
endif
clean-files     := *.dtb *.dtbo
