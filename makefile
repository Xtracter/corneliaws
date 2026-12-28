# Select a native build by default. Override PLATFORM=linux or PLATFORM=windows.
ifeq ($(origin PLATFORM), undefined)
  ifeq ($(OS),Windows_NT)
    PLATFORM := windows
  else
    PLATFORM := linux
  endif
endif

ifeq ($(PLATFORM),windows)
  include makefile.windows
else
  ifeq ($(PLATFORM),linux)
    include makefile.linux
  else
    $(error Unsupported PLATFORM=$(PLATFORM); use linux or windows)
  endif
endif
