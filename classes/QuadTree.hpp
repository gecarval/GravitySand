#ifndef QUADTREE_HPP
#define QUADTREE_HPP

#include "../classes/Particle.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

inline constexpr std::size_t MAX_CAPACITY = 6;

enum QUADSECTOR {
	PARENT = (1 << 0),
	NORTH_WEST = (1 << 1),
	NORTH_EAST = (1 << 2),
	SOUTH_WEST = (1 << 3),
	SOUTH_EAST = (1 << 4),
};

class QuadTree {
  private:
	QuadTree		 *parent;
	QuadTree		 *nw;
	QuadTree		 *ne;
	QuadTree		 *sw;
	QuadTree		 *se;
	Particle		 *p[MAX_CAPACITY];
	raylib::Rectangle quad;
	raylib::Vector2	  massCenter;
	raylib::Vector2	  min;
	raylib::Vector2	  max;
	double_t		  totalMass;
	size_t			  level;
	size_t			  count;
	uint8_t			  sector;
	bool			  divided;

	void calcCenterOfMass(void);
	void subDivide(void);

  public:
	QuadTree();
	~QuadTree();
	QuadTree(QuadTree *parent, const raylib::Rectangle &quad, const size_t &lvl,
			 const uint8_t &sector);
	void				   clear(void);
	void				   insert(Particle *p);
	void				   build(std::vector<Particle>	&p,
								 const raylib::Rectangle &bounds);
	void				   renderQuads(float pixel) const;
	void				   setTotalMass(const double_t &m);
	const double_t		  &getTotalMass(void) const;
	void				   setMassCenter(const raylib::Vector2 &v);
	const raylib::Vector2 &getMassCenter(void) const;
	void				   setMin(const raylib::Vector2 &v);
	const raylib::Vector2 &getMin(void) const;
	void				   setMax(const raylib::Vector2 &v);
	const raylib::Vector2 &getMax(void) const;
	void				   setLevel(const size_t &lvl);
	const size_t		  &getLevel(void) const;
	void				   isDivided(const bool &state);
	const bool			  &isDivided(void) const;
	bool				   isEmpty(void) const;
	void				   setSector(const std::uint8_t &sector);
	const std::uint8_t	  &getSector(void) const;
	void				   setChildren(QuadTree *node, const uint8_t &sector);
	QuadTree			  *getChildren(const uint8_t &sector) const;
	void				   setParent(QuadTree *node);
	QuadTree			  *getParent(void) const;
	Particle *const		  *getParticles(void) const;
};

#endif
