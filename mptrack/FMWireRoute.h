/*
 * FMWireRoute.h
 * -------------
 * Purpose: Paths of the wires between operator nodes.
 * Notes  : A path depends only on where the nodes are, not on who placed them.
 * Authors: OpenFMT contributors
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */


#pragma once

#include "openmpt/all/BuildSettings.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <vector>

OPENMPT_NAMESPACE_BEGIN

namespace FMNodes
{

// Вперёд провод идёт плавной кривой и огибает узлы на пути, назад — дорожкой
// между рядами. Короткие провода прокладываются первыми, обратные — последними:
// так длинные ложатся снаружи.
class WireRouter
{
public:
	using Point = Gdiplus::PointF;
	using Path = std::vector<Point>;  // начало, затем по три точки на звено

	struct Box
	{
		float left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f;
		int node = 0;        // номер узла
		uint32 targets = 0;  // к каким номерам от него идут провода (на выход — старший бит)
		bool listens = false;  // приходят ли провода к нему
	};

	std::vector<Box> boxes;
	Gdiplus::RectF field;      // за эти края провод не выходит
	float width = 0.0f, height = 0.0f;  // размеры узла
	float outLeft = 0.0f;      // левый край выхода

	// Плавная кривая: выходит вправо, входит слева.
	static Path Curve(Point from, Point to, float width)
	{
		const float bend = Bend(from, to, width);
		return {from, Point(from.X + bend, from.Y), Point(to.X - bend, to.Y), to};
	}

	Path Route(Point from, Point to)
	{
		return to.X < from.X ? Back(from, to) : Forward(from, to);
	}

private:
	struct Lane { float left, right, y; };
	std::vector<Lane> m_lanes;

	static float Bend(Point from, Point to, float width)
	{
		return std::max(std::abs(to.X - from.X) / 2, std::min(width * 0.5f, std::abs(to.Y - from.Y) / 2));
	}
	static float At(float a, float b, float c, float d, float t)
	{
		const float s = 1.0f - t;
		return s * s * s * a + 3 * s * s * t * b + 3 * s * t * t * c + t * t * t * d;
	}
	float Gap() const { return height * 0.3f; }
	float Spacing() const { return height * 0.22f; }
	// Насколько отрезок low…high по высоте задевает узел вместе с полем вокруг.
	float Depth(const Box &box, float low, float high) const
	{
		return std::max(0.0f, std::min(high - (box.top - Gap()), (box.bottom + Gap()) - low));
	}
	float Outside(float y) const
	{
		return std::max({0.0f, field.Y - y, y - field.GetBottom()});
	}

	Path Forward(Point from, Point to)
	{
		const Path simple = Curve(from, to, width);
		const float dx = to.X - from.X, side = std::min(width * 0.25f, dx * 0.2f);
		if(simple[1].X - from.X > dx)
			return simple;
		// Узлы на пути: где они и какую высоту там занимает кривая.
		struct Obstacle { size_t box; float left, right, low, high; };
		std::vector<Obstacle> obstacles;
		constexpr int Steps = 48;
		float curveX[Steps + 1], curveY[Steps + 1];
		for(int i = 0; i <= Steps; i++)
		{
			const float t = static_cast<float>(i) / Steps;
			curveX[i] = At(simple[0].X, simple[1].X, simple[2].X, simple[3].X, t);
			curveY[i] = At(simple[0].Y, simple[1].Y, simple[2].Y, simple[3].Y, t);
		}
		const auto heightAt = [&](float x)
		{
			int i = 1;
			while(i < Steps && curveX[i] < x)
				i++;
			const float length = curveX[i] - curveX[i - 1];
			return curveY[i - 1] + (curveY[i] - curveY[i - 1]) * (length > 0 ? std::clamp((x - curveX[i - 1]) / length, 0.0f, 1.0f) : 0.0f);
		};
		bool blocked = false;
		for(size_t i = 0; i < boxes.size(); i++)
		{
			const float left = std::max(boxes[i].left, from.X + side), right = std::min(boxes[i].right, to.X - side);
			if(left >= right)
				continue;
			const float a = heightAt(left), b = heightAt(right);
			obstacles.push_back({i, left, right, std::min(a, b), std::max(a, b)});
			blocked |= Depth(boxes[i], obstacles.back().low, obstacles.back().high) > 0.0f;
		}
		if(!blocked)
			return simple;
		std::sort(obstacles.begin(), obstacles.end(), [](const auto &a, const auto &b) { return a.left < b.left; });
		// В одном столбце первым идёт тот, к кому пришёл провод от узла из прошлого столбца.
		const auto isWired = [this](const Obstacle &a, const Obstacle &b) { return ((boxes[a.box].targets >> boxes[b.box].node) & 1) != 0; };
		for(size_t i = 1; i < obstacles.size(); i++)
		{
			for(size_t j = i + 1; j < obstacles.size() && obstacles[j].left < obstacles[i].left + width * 0.5f; j++)
			{
				if(!isWired(obstacles[i - 1], obstacles[i]) && isWired(obstacles[i - 1], obstacles[j]))
					std::swap(obstacles[i], obstacles[j]);
			}
		}

		// Возможные сдвиги кривой: над узлом, под ним или посередине узкого прохода.
		std::vector<float> shifts{0.0f};
		for(const auto &a : obstacles)
		{
			const float below = boxes[a.box].bottom + Gap() - a.low;
			shifts.push_back(boxes[a.box].top - Gap() - a.high);
			shifts.push_back(below);
			for(const auto &b : obstacles)
			{
				const float above = boxes[b.box].top - Gap() - b.high;
				if(&a != &b && above < below && boxes[b.box].top > boxes[a.box].bottom)
					shifts.push_back((above + below) / 2);
			}
		}
		// Для каждого узла — свой сдвиг; дорого обходятся наезд, длина и скачки.
		const size_t count = shifts.size();
		std::vector<std::vector<float>> cost(obstacles.size(), std::vector<float>(count));
		std::vector<std::vector<size_t>> previous(obstacles.size(), std::vector<size_t>(count));
		const auto above = [&](const Obstacle &o, float shift) { return (o.low + o.high) / 2 + shift < (boxes[o.box].top + boxes[o.box].bottom) / 2; };
		for(size_t i = 0; i < obstacles.size(); i++)
		{
			const auto &o = obstacles[i];
			for(size_t k = 0; k < count; k++)
			{
				const float own = std::abs(shifts[k]) + 20.0f * (Depth(boxes[o.box], o.low + shifts[k], o.high + shifts[k]) + Outside(o.low + shifts[k]) + Outside(o.high + shifts[k]));
				if(!i)
				{
					cost[i][k] = own + std::abs(shifts[k]);
					continue;
				}
				const auto &last = obstacles[i - 1];
				const bool wired = isWired(last, o);
				// Чем теснее между узлами, тем дороже переход на другую высоту.
				const float change = 1.0f + std::min(width * 0.5f / std::max(o.left - last.right, 1.0f), 19.0f);
				cost[i][k] = FLT_MAX;
				for(size_t n = 0; n < count; n++)
				{
					// Между двумя соединёнными узлами лучше не переходить на другую сторону.
					const float value = cost[i - 1][n] + own + std::abs(shifts[k] - shifts[n]) * change
						+ (wired && above(last, shifts[n]) != above(o, shifts[k]) ? height * 5 : 0.0f);
					if(value < cost[i][k])
					{
						cost[i][k] = value;
						previous[i][k] = n;
					}
				}
			}
		}
		size_t best = 0;
		for(size_t k = 0; k < count; k++)
		{
			if(cost.back()[k] + std::abs(shifts[k]) < cost.back()[best] + std::abs(shifts[best]))
				best = k;
		}
		struct Pass { float left, right, limit; bool above; };  // выше или ниже какой высоты пройти над узлом
		std::vector<Pass> passes;
		for(size_t i = obstacles.size(); i-- > 0; best = previous[i][best])
		{
			const auto &o = obstacles[i];
			const float low = o.low + shifts[best], high = o.high + shifts[best];
			passes.push_back({o.left, o.right, shifts[best] < 0 ? high : low, shifts[best] < 0});
			// Следующий провод обойдёт этот узел чуть дальше.
			auto &box = boxes[o.box];
			if(high < box.top && high > box.top - Gap() - Spacing())
				box.top = std::min(box.top, high - Spacing() + Gap());
			else if(low > box.bottom && low < box.bottom + Gap() + Spacing())
				box.bottom = std::max(box.bottom, low + Spacing() - Gap());
		}
		// Сдвиг только там, где он нужен: вдоль узла провод идёт ровно, а не горбом.
		const auto needed = [&](float x)
		{
			const float at = heightAt(x);
			float shift = 0.0f;
			for(const auto &pass : passes)
			{
				if(x < pass.left || x > pass.right)
					continue;
				const float own = pass.above ? std::min(0.0f, pass.limit - at) : std::max(0.0f, pass.limit - at);
				if(std::abs(own) > std::abs(shift))
					shift = own;
			}
			return shift;
		};
		// Участки вдоль узлов, а между ними — плавные переходы.
		struct Span { float left, right; };
		std::vector<Span> spans{{from.X, from.X}};
		std::sort(passes.begin(), passes.end(), [](const Pass &a, const Pass &b) { return a.left < b.left; });
		for(const auto &pass : passes)
		{
			if(spans.size() > 1 && pass.left <= spans.back().right)
				spans.back().right = std::max(spans.back().right, pass.right);
			else
				spans.push_back({pass.left, pass.right});
		}
		spans.push_back({to.X, to.X});
		const auto shiftAt = [&](float x)
		{
			size_t i = 1;
			while(i + 1 < spans.size() && x > spans[i].right)
				i++;
			if(x >= spans[i].left)
				return needed(x);
			const float start = spans[i - 1].right, end = spans[i].left, length = end - start, step = std::min(length, 4.0f), t = (x - start) / length;
			const float a = needed(start), b = needed(end);
			const float slopeA = i > 1 ? (a - needed(start - step)) / step * length : 0.0f, slopeB = i + 1 < spans.size() ? (needed(end + step) - b) / step * length : 0.0f;
			return a + (b - a) * t * t * (3 - 2 * t) + slopeA * t * (1 - t) * (1 - t) - slopeB * t * t * (1 - t);
		};
		constexpr int Parts = Steps / 2;
		std::vector<Point> line(Parts + 1);
		for(int i = 0; i <= Parts; i++)
			line[i] = Point(curveX[i * 2], curveY[i * 2] + shiftAt(curveX[i * 2]));
		line.front() = from;
		line.back() = to;
		return Smooth(line);
	}

	// Кривая через точки; у концов — горизонтально.
	static Path Smooth(const std::vector<Point> &line)
	{
		Path path{line.front()};
		const auto slope = [&line](size_t i)
		{
			if(!i || i + 1 == line.size())
				return Point(std::abs(line[i ? i : 1].X - line[i ? i - 1 : 0].X), 0.0f);
			return Point((line[i + 1].X - line[i - 1].X) / 2, (line[i + 1].Y - line[i - 1].Y) / 2);
		};
		for(size_t i = 1; i < line.size(); i++)
		{
			const Point a = slope(i - 1), b = slope(i);
			path.emplace_back(line[i - 1].X + a.X / 3, line[i - 1].Y + a.Y / 3);
			path.emplace_back(line[i].X - b.X / 3, line[i].Y - b.Y / 3);
			path.push_back(line[i]);
		}
		return path;
	}

	Path Back(Point from, Point to)
	{
		const float middle = (from.Y + to.Y) / 2;
		std::vector<float> lanes{middle};
		std::vector<const Box *> across;
		for(const auto &box : boxes)
		{
			if(box.right > to.X && box.left < from.X)
				across.push_back(&box);
		}
		for(const auto *a : across)
		{
			lanes.push_back(a->top - Gap());
			lanes.push_back(a->bottom + Gap());
			for(const auto *b : across)
			{
				if(b->top > a->bottom && b->top - a->bottom < Gap() * 2)
					lanes.push_back((b->top + a->bottom) / 2);
			}
		}
		for(size_t i = 0, count = lanes.size(); i < count; i++)
		{
			lanes.push_back(lanes[i] - Spacing());
			lanes.push_back(lanes[i] + Spacing());
		}
		// Развороты не выходят за край и не залезают на выход.
		const auto turn = [&](float end, float y, float room) { return std::max(std::min({std::abs(y - end) * 0.7f, width * 0.45f, room / 0.75f}), height * 0.15f); };
		const auto turnRight = [&](float y) { return turn(from.Y, y, (from.X < outLeft ? outLeft : field.GetRight()) - from.X); };
		const auto turnLeft = [&](float y) { return turn(to.Y, y, to.X - field.X); };
		const auto cost = [&](float y)
		{
			// Узлы, которые заденет разворот, и чужие провода, которые он пересечёт.
			const float right = from.X + turnRight(y) * 0.75f, left = to.X - turnLeft(y) * 0.75f;
			const auto touches = [&](const Box &box, float x0, float x1, float end)
			{
				return box.right > x0 && box.left < x1 && box.bottom > std::min(end, y) && box.top < std::max(end, y);
			};
			float turns = 0.0f;
			for(const auto &box : boxes)
			{
				if(box.left > from.X - width * 0.5f && touches(box, from.X, right, from.Y))
					turns += height * 3;
				if(box.right < to.X + width * 0.5f && touches(box, left, to.X, to.Y))
					turns += height * 3;
				const float center = (box.top + box.bottom) / 2;
				const auto between = [&](float end) { return center > std::min(end, y) + 1.0f && center < std::max(end, y) - 1.0f; };
				if(box.targets && std::abs(box.right - from.X) < width * 0.5f && between(from.Y))
					turns += height * 2;
				if(box.listens && std::abs(box.left - to.X) < width * 0.5f && between(to.Y))
					turns += height * 2;
			}
			float sum = std::abs(y - from.Y) + std::abs(y - to.Y) + std::abs(y - middle) * 0.05f + turns + Outside(y) * 20.0f;
			for(const auto *box : across)
				sum += Depth(*box, y, y) * 20.0f;
			for(const auto &lane : m_lanes)
			{
				if(lane.right > to.X && lane.left < from.X)
					sum += std::max(0.0f, Spacing() - std::abs(lane.y - y)) * 8.0f;
			}
			return sum;
		};
		const float y = *std::min_element(lanes.begin(), lanes.end(), [&](float a, float b) { return cost(a) < cost(b); });
		m_lanes.push_back({to.X, from.X, y});
		const float right = turnRight(y), left = turnLeft(y);
		return {from, Point(from.X + right, from.Y), Point(from.X + right, y), Point(from.X, y),
			Point(from.X + (to.X - from.X) / 3, y), Point(to.X + (from.X - to.X) / 3, y), Point(to.X, y),
			Point(to.X - left, y), Point(to.X - left, to.Y), to};
	}
};

}  // namespace FMNodes

OPENMPT_NAMESPACE_END
