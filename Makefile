OBJ_DIR			=	.objs
SOURCES_DIR		=	sources

ZYDIS_DIR       = zydis
ZYDIS_BUILD_DIR = $(ZYDIS_DIR)/build
ZYDIS_LIB       = $(ZYDIS_BUILD_DIR)/libZydis.a

ifeq ($(wildcard $(ZYDIS_DIR)/.),)
$(error $(RED)Error: $(ZYDIS_DIR) directory not found. Please ensure you have cloned submodules using: git submodule update --init --recursive$(DEFAULT))
endif

SRCS		=	$(shell find $(SOURCES_DIR) -name "*.c")
OBJS		=	$(patsubst $(SOURCES_DIR)%.c, $(OBJ_DIR)%.o, $(SRCS))

SRCS_ASM		=	$(shell find $(SOURCES_DIR) -name "*.asm")
OBJS_ASM		=	$(patsubst $(SOURCES_DIR)%.asm, $(OBJ_DIR)%.o, $(SRCS_ASM))

DEPS		=	$(OBJS:.o=.d)

HEADERS_DIR		=	includes
HEADERS			=	$(shell find $(HEADERS_DIR) -name "*.h") $(shell find $(SOURCES_DIR) -name "*.h")

CC				=	gcc
ASM				=	nasm
RM				=	rm -f
CXXFLAGS		=	-g3 #-Wall -Wextra -Werror
DEPSFLAG		=	-MMD -MP
CFLAGS			=	-I $(HEADERS_DIR) -I $(SOURCES_DIR) -I $(ZYDIS_DIR)/include -I $(ZYDIS_DIR)/dependencies/zycore/include $(CXXFLAGS)

ifeq ($(shell uname), Darwin)
	ASMFLAGS	=	-f macho64 -D __APPLE__
else
	ASMFLAGS	=	-f elf64 -D __LINUX__
endif

NAME			=	metamorph

GREEN			=	\033[1;32m
BLUE			=	\033[1;34m
RED				=	\033[1;31m
YELLOW			=	\033[1;33m
DEFAULT			=	\033[0m
UP				=	"\033[A"
CUT				=	"\033[K"

all: $(NAME)

$(OBJ_DIR)/%.o: $(SOURCES_DIR)/%.c $(HEADERS) Makefile
	@mkdir -p $(@D)
	@echo "$(YELLOW)Compiling [$<]$(DEFAULT)"
	@$(CC) $(CFLAGS) $(DEPSFLAG) -c $< -o $@
	@printf ${UP}${CUT}

$(OBJ_DIR)/%.o: $(SOURCES_DIR)/%.asm $(HEADERS)
	@mkdir -p $(@D)
	@echo "$(YELLOW)Compiling [$<]$(DEFAULT)"
	@$(ASM) $(ASMFLAGS) $< -o $@
	@printf ${UP}${CUT}

$(ZYDIS_LIB):
	@echo "$(BLUE)Configuring and building Zydis...$(DEFAULT)"
	@mkdir -p $(ZYDIS_BUILD_DIR)
	@cd $(ZYDIS_BUILD_DIR) && cmake .. -DCMAKE_BUILD_TYPE=Release -DZYDIS_BUILD_EXAMPLES=OFF -DZYDIS_BUILD_TOOLS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON
	@make -C $(ZYDIS_BUILD_DIR)

$(NAME): $(ZYDIS_LIB) $(OBJS) $(OBJS_ASM)
	@echo "$(BLUE)Linking $(NAME)...$(DEFAULT)"
	@$(CC) $(OBJS) $(OBJS_ASM) $(ZYDIS_LIB) -o $(NAME) -no-pie
	@echo "$(GREEN)$(NAME) compiled!$(DEFAULT)"

-include $(DEPS)

clean:
	@echo "$(RED)Cleaning build folder$(DEFAULT)"
	@$(RM) -r $(OBJ_DIR)
	@@make -C $(ZYDIS_BUILD_DIR) clean

fclean: clean
	@echo "$(RED)Cleaning $(NAME)$(DEFAULT)"
	@$(RM) $(NAME)

re:				fclean all

.PHONY:			all clean fclean re bonus