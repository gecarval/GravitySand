#
# Gerson Carvalho
# GravitySand v0.11b
#

CXX = g++
CXXFLAGS = -Wall -Wextra -Werror -g -O2 -fopenmp
STDRULE = -std=c++20
NAME = gravsim
DEBUG = valgrind --leak-check=full --show-leak-kinds=all --track-origins=yes --suppressions=./valgrind.supp -s

SRC =	./classes/core/Object.cpp			\
		./classes/ui/Focus.cpp				\
		./classes/ui/UI.cpp					\
		./classes/ui/Button.cpp				\
		./classes/ui/Slider.cpp				\
		./classes/ui/Dropdown.cpp			\
		./classes/ui/FlexBox.cpp			\
		./classes/ui/ContextMenu.cpp		\
		./classes/ui/TabBar.cpp				\
		./classes/ui/Checkbox.cpp			\
		./classes/game/GLFunctions.cpp		\
		./classes/game/Random.cpp			\
		./classes/game/Settings.cpp			\
		./classes/game/SimClock.cpp			\
		./classes/game/Substance.cpp		\
		./classes/game/MaterialRegistry.cpp	\
		./classes/game/World.cpp			\
		./classes/game/WorldThermal.cpp		\
		./classes/game/WorldGravity.cpp		\
		./classes/game/WorldBodies.cpp		\
		./classes/game/GravityField.cpp		\
		./classes/game/GpuGravity.cpp		\
		./classes/game/GpuHeat.cpp			\
		./classes/game/GpuTree.cpp			\
		./classes/game/WorldIO.cpp			\
		./classes/game/Keymap.cpp			\
		./classes/game/ReactionTable.cpp	\
		./classes/game/Brush.cpp			\
		./classes/game/MaterialPalette.cpp	\
		./classes/game/CameraController.cpp	\
		./classes/game/Notifications.cpp	\
		./classes/game/SettingsPanel.cpp	\
		./classes/game/Hud.cpp				\
		./classes/game/Menus.cpp			\
		./classes/game/App.cpp				\
		./srcs/main.cpp

# `make PROFILE=1` builds with Tracy zones (fetched into lib/tracy on first
# use). Connect with the Tracy profiler of the same version as TRACY_TAG.
TRACY_TAG = v0.15.1
TRACY_DIR = ./lib/tracy
ifeq ($(PROFILE),1)
CXXFLAGS += -DTRACY_ENABLE
SRC += $(TRACY_DIR)/public/TracyClient.cpp
TRACY_FETCH = $(TRACY_DIR)/public/TracyClient.cpp
endif

INCS = -I./classes/							\
	   -I./classes/core/					\
	   -I./classes/game/					\
	   -I./classes/ui/						\
	   -I./includes							\
	   -I./includes/raylib/					\
	   -I$(TRACY_DIR)/public

LIBS = ./lib/libraylib.a -lGL -lm -lpthread -ldl -lrt -lX11

INCLUDES = $(wildcard ./classes/core/*.hpp)	\
		   $(wildcard ./classes/game/*.hpp)	\
		   $(wildcard ./classes/ui/*.hpp)

OBJS = $(SRC:.cpp=.o)
RM = rm -f

all: $(NAME)

$(TRACY_DIR)/public/TracyClient.cpp:
	git clone --depth 1 --branch $(TRACY_TAG) https://github.com/wolfpld/tracy $(TRACY_DIR)

# Tracy's own source is built without our -Werror.
$(TRACY_DIR)/public/TracyClient.o: $(TRACY_DIR)/public/TracyClient.cpp
	$(CXX) -O2 -g $(STDRULE) -DTRACY_ENABLE -I$(TRACY_DIR)/public -c $< -o $@

$(NAME): $(TRACY_FETCH) $(OBJS)
	$(CXX) $(CXXFLAGS) $(STDRULE) $(OBJS) -o $(NAME) $(LIBS)

%.o: %.cpp $(INCLUDES) | $(TRACY_FETCH)
	$(CXX) $(CXXFLAGS) $(STDRULE) $(INCS) -c $< -o $@

clean:
	$(RM) $(OBJS)

fclean: clean
	$(RM) $(NAME)

re: fclean all

run: all
	./$(NAME)

debug:
	$(DEBUG) ./$(NAME)

.PHONY: all clean fclean re run debug

# Headless simulation tests (no window): grid invariants, edges, chunks,
# determinism, sinking, levelling, gas bands. `make test SAN=1` adds ASan/UBSan.
TEST_SRC = ./tests/sim_test.cpp ./classes/game/World.cpp \
		   ./classes/game/WorldThermal.cpp ./classes/game/ReactionTable.cpp \
		   ./classes/game/WorldGravity.cpp ./classes/game/WorldBodies.cpp ./classes/game/GravityField.cpp \
		   ./classes/game/WorldIO.cpp ./classes/game/Keymap.cpp \
		   ./classes/game/Substance.cpp ./classes/game/MaterialRegistry.cpp \
		   ./classes/game/Random.cpp ./classes/game/Settings.cpp \
		   ./classes/core/Object.cpp
TEST_FLAGS = -fopenmp $(if $(SAN),-O1 -g -fsanitize=address$(,)undefined,-O2 -g)
, := ,

test:
	$(CXX) $(STDRULE) $(TEST_FLAGS) $(INCS) $(TEST_SRC) -o sim_test $(LIBS)
	./sim_test

.PHONY: test

# GPU path checks with a headless EGL context (no window): `make gputest`.
GPU_SRC = $(filter-out ./tests/sim_test.cpp,$(TEST_SRC)) \
		  ./classes/game/GpuGravity.cpp ./classes/game/GpuHeat.cpp ./classes/game/GpuTree.cpp ./classes/game/GLFunctions.cpp

gputest:
	$(CXX) $(STDRULE) -fopenmp -O2 -g $(INCS) -I./tests ./tests/gpu_test.cpp $(GPU_SRC) -o gpu_test $(LIBS) -lEGL
	./gpu_test
	GPU_GLSL330=1 ./gpu_test

.PHONY: gputest

# Gravity benchmark, CPU vs GPU at 10k / 100k / 1M particles: `make bench`.
bench:
	$(CXX) $(STDRULE) -fopenmp -O2 -g $(INCS) -I./tests ./tests/bench.cpp $(GPU_SRC) -o bench $(LIBS) -lEGL
	./bench

.PHONY: bench
