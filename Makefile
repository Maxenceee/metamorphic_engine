NAME            := metamorph
LIB_NAME        := libmetamorph.a

SOURCES_DIR     := sources
HEADERS_DIR     := includes
OBJ_DIR         := .objs

ZYDIS_DIR       := zydis
ZYDIS_BUILD_DIR := $(ZYDIS_DIR)/build
ZYDIS_LIB       := $(ZYDIS_BUILD_DIR)/libZydis.a

ifeq ($(wildcard $(ZYDIS_DIR)/.),)
$(error Error: $(ZYDIS_DIR) directory not found. Run: git submodule update --init --recursive)
endif

UNAME_S         := $(shell uname -s)
ASM             := nasm
AR              := ar
RM              := rm -rf

ifeq ($(UNAME_S), Darwin)
	CC          := cc -arch x86_64
	ASMFLAGS    := -f macho64 -D __APPLE__
	LFLAGS      :=
else
	CC          := cc
	ASMFLAGS    := -f elf64 -D __LINUX__
	LFLAGS      := -no-pie
endif

CFLAGS          := -Wall -Wextra -Werror -g3
DEPSFLAGS       := -MMD -MP
INCLUDES        := -I $(HEADERS_DIR) -I $(SOURCES_DIR) \
                   -I $(ZYDIS_DIR)/include -I $(ZYDIS_DIR)/dependencies/zycore/include
ALL_CFLAGS      := $(CFLAGS) $(DEPSFLAGS) $(INCLUDES)

CLI_DIR         := $(SOURCES_DIR)/cli
LIB_SRCS        := $(shell find $(SOURCES_DIR) -name "*.c" -not -path "$(CLI_DIR)/*" 2>/dev/null)
CLI_SRCS        := $(shell find $(CLI_DIR) -name "*.c" 2>/dev/null)
ASM_SRCS        := $(shell find $(SOURCES_DIR) -name "*.asm" 2>/dev/null)

LIB_OBJS        := $(patsubst $(SOURCES_DIR)/%.c, $(OBJ_DIR)/%.o, $(LIB_SRCS))
CLI_OBJS        := $(patsubst $(SOURCES_DIR)/%.c, $(OBJ_DIR)/%.o, $(CLI_SRCS)) \
                   $(patsubst $(SOURCES_DIR)/%.asm, $(OBJ_DIR)/%.o, $(ASM_SRCS))
ALL_OBJS        := $(LIB_OBJS) $(CLI_OBJS)
ALL_DEPS        := $(patsubst $(SOURCES_DIR)/%.c, $(OBJ_DIR)/%.d, $(LIB_SRCS) $(CLI_SRCS))

TOTAL_FILES     := $(words $(ALL_OBJS))
CURRENT_FILE    := 0

BOLD            := \033[1m
DIM             := \033[2m
CYAN            := \033[36m
GREEN           := \033[32m
YELLOW          := \033[33m
BLUE            := \033[34m
RED             := \033[31m
RESET           := \033[0m

get_file_size = $$(du -h $(1) 2>/dev/null | awk '{print $$1}')

define update_progress
	$(eval CURRENT_FILE=$(shell expr $(CURRENT_FILE) + 1))
	$(eval PERCENT=$(shell expr $(CURRENT_FILE) \* 100 / $(TOTAL_FILES)))
	$(eval PROGRESS=$(shell expr $(CURRENT_FILE) \* 20 / $(TOTAL_FILES)))
	$(eval REMAINING=$(shell expr 20 - $(PROGRESS)))
	@printf "\r\033[K   $(GREEN)✔$(RESET) %b %-50s$(RESET)\n" "$(1)" "$(2)"
	@printf "   [$(GREEN)%s$(DIM)%s$(RESET)] %3d%%" \
		"$(shell printf '%0.s#' $$(seq 1 $(PROGRESS) 2>/dev/null))" \
		"$(shell printf '%0.s-' $$(seq 1 $(REMAINING) 2>/dev/null))" \
		"$(PERCENT)"
endef

define compile_c
	@ERR=$$( $(CC) -fdiagnostics-color=always $(ALL_CFLAGS) -c $(1) -o $(2) 2>&1 ); \
	if [ $$? -ne 0 ]; then \
		printf "\r\033[K   $(RED)✖ Error compiling $(1)$(RESET)\n\n%s\n" "$$ERR"; \
		exit 1; \
	elif [ -n "$$ERR" ]; then \
		printf "\r\033[K   $(YELLOW)⚠ Warning in $(1)$(RESET)\n\n%s\n" "$$ERR"; \
	fi
endef

define compile_asm
	@ERR=$$( $(ASM) $(ASMFLAGS) $(1) -o $(2) 2>&1 ); \
	if [ $$? -ne 0 ]; then \
		printf "\r\033[K   $(RED)✖ Error assembling $(1)$(RESET)\n\n%s\n" "$$ERR"; \
		exit 1; \
	elif [ -n "$$ERR" ]; then \
		printf "\r\033[K   $(YELLOW)⚠ Warning in $(1)$(RESET)\n\n%s\n" "$$ERR"; \
	fi
endef

define archive_lib
	@printf "\r\033[K\n   $(BOLD)$(CYAN)Archiving $(LIB_NAME)...$(RESET)\n"
	@$(RM) $(LIB_NAME)
	@$(AR) rcs $(LIB_NAME) $(LIB_OBJS)
	@printf "   $(GREEN)✔ $(LIB_NAME) built!$(RESET) $(DIM)(%s)$(RESET)\n" "$(call get_file_size,$(LIB_NAME))"
endef

define link_binary
	@printf "   $(BOLD)$(BLUE)Linking $(NAME)...$(RESET)\n"
	@ERR=$$( $(CC) -fdiagnostics-color=always $(ALL_CFLAGS) $(CLI_OBJS) $(LIB_NAME) $(ZYDIS_LIB) -o $(NAME) $(LFLAGS) 2>&1 ); \
	if [ $$? -ne 0 ] || [ ! -f $(NAME) ]; then \
		printf "   $(RED)✖ Failed to link $(NAME)$(RESET)\n\n%s\n" "$$ERR"; \
		exit 1; \
	fi
	@printf "   $(GREEN)✔ $(NAME) compiled successfully!$(RESET) $(DIM)(%s)$(RESET)\n\n" "$(call get_file_size,$(NAME))"
endef

all: $(LIB_NAME) $(NAME)

$(ZYDIS_LIB):
	@printf "   $(BLUE)➤ Configuring and building Zydis...$(RESET)\n"
	@mkdir -p $(ZYDIS_BUILD_DIR)
	@cd $(ZYDIS_BUILD_DIR) && cmake .. -DCMAKE_BUILD_TYPE=Release -DZYDIS_BUILD_EXAMPLES=OFF -DZYDIS_BUILD_TOOLS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON
	@$(MAKE) --no-print-directory -C $(ZYDIS_BUILD_DIR)

$(OBJ_DIR)/%.o: $(SOURCES_DIR)/%.c Makefile
	@mkdir -p $(@D)
	$(call update_progress,$(YELLOW)Compiling C  $(RESET),$<)
	$(call compile_c,$<,$@)

$(OBJ_DIR)/%.o: $(SOURCES_DIR)/%.asm Makefile
	@mkdir -p $(@D)
	$(call update_progress,$(CYAN)Assembling   $(RESET),$<)
	$(call compile_asm,$<,$@)

$(LIB_NAME): $(LIB_OBJS)
	$(call archive_lib)

$(NAME): $(ZYDIS_LIB) $(LIB_NAME) $(CLI_OBJS)
	$(call link_binary)

-include $(ALL_DEPS)

clean:
	@printf "   $(RED)➤ Cleaning objects...$(RESET)\n"
	@$(RM) $(OBJ_DIR)

fclean: clean
	@printf "   $(RED)➤ Removing library & executable...$(RESET)\n"
	@$(RM) $(LIB_NAME) $(NAME)

re: fclean all

.PHONY: all clean fclean re
