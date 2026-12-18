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
		./classes/Particle.cpp				\
		./classes/QuadTree.cpp				\
		./classes/Gravity.cpp				\
		./classes/game/GLFunctions.cpp		\
		./classes/game/Random.cpp			\
		./classes/game/Settings.cpp			\
		./classes/game/SimClock.cpp			\
		./classes/game/World.cpp			\
		./classes/game/CameraController.cpp	\
		./classes/game/Notifications.cpp	\
		./classes/game/SettingsPanel.cpp	\
		./classes/game/Hud.cpp				\
		./classes/game/Menus.cpp			\
		./classes/game/App.cpp				\
		./srcs/main.cpp

INCS = -I./classes/							\
	   -I./classes/core/					\
	   -I./classes/game/					\
	   -I./classes/ui/						\
	   -I./includes							\
	   -I./includes/raylib/

LIBS = ./lib/libraylib.a -lGL -lm -lpthread -ldl -lrt -lX11

INCLUDES = ./classes/Particle.hpp	\
		   ./classes/Gravity.hpp	\
		   ./classes/QuadTree.hpp	\
		   $(wildcard ./classes/core/*.hpp)	\
		   $(wildcard ./classes/game/*.hpp)	\
		   $(wildcard ./classes/ui/*.hpp)

OBJS = $(SRC:.cpp=.o)
RM = rm -f

all: $(NAME)

$(NAME): $(OBJS)
	$(CXX) $(CXXFLAGS) $(STDRULE) $(OBJS) -o $(NAME) $(LIBS)

%.o: %.cpp $(INCLUDES)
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
