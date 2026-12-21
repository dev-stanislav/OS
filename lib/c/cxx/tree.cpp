// Red-black trees for std::map and std::set.
#include <__tree>

namespace std::__cxx {

tree_node *tree_next(tree_node *n) noexcept
{
    if (n->right) {
        for (n = n->right; n->left;) n = n->left;
        return n;
    }
    tree_node *up = n->up;
    while (n == up->right) n = up, up = up->up;
    // From the last node this climbs to the head; if the root has no right
    // child, n is the head and `up` the root.
    return n->right != up ? up : n;
}
tree_node *tree_previous(tree_node *n) noexcept
{
    if (n->red && n->up && n->up->up == n) return n->right;     // the head: the last node
    if (n->left) {
        for (n = n->left; n->right;) n = n->right;
        return n;
    }
    tree_node *up = n->up;
    while (n == up->left) n = up, up = up->up;
    return up;
}

// Puts `to` where `n` hangs in the tree.
static void replace(tree_node *n, tree_node *to, tree_node &head) noexcept
{
    if (n->up == &head) head.up = to;
    else if (n->up->left == n) n->up->left = to;
    else n->up->right = to;
    if (to) to->up = n->up;
}
static void rotate(tree_node *n, bool left, tree_node &head) noexcept
{
    tree_node *child = left ? n->right : n->left, *&inner = left ? child->left : child->right;
    (left ? n->right : n->left) = inner;
    if (inner) inner->up = n;
    replace(n, child, head);
    inner = n;
    n->up = child;
}

void tree_insert(tree_node *n, tree_node *parent, bool left, tree_node &head) noexcept
{
    n->up = parent, n->left = n->right = nullptr, n->red = true;
    if (parent == &head) {
        head.up = head.left = head.right = n;
    } else if (left) {
        parent->left = n;
        if (head.left == parent) head.left = n;
    } else {
        parent->right = n;
        if (head.right == parent) head.right = n;
    }
    // A red node must not have a red parent.
    while (n != head.up && n->up->red) {
        tree_node *p = n->up, *g = p->up;
        bool side = p == g->left;
        tree_node *uncle = side ? g->right : g->left;
        if (uncle && uncle->red) {
            p->red = uncle->red = false;
            g->red = true;
            n = g;
            continue;
        }
        if (n == (side ? p->right : p->left)) rotate(p, side, head), p = n;
        p->red = false;
        g->red = true;
        rotate(g, !side, head);
        break;
    }
    head.up->red = false;
}

void tree_remove(tree_node *n, tree_node &head) noexcept
{
    if (head.left == n) head.left = tree_next(n);
    if (head.right == n) head.right = tree_previous(n);
    tree_node *child, *parent;          // `child` (or null) lost a black node above it
    bool removed_red;
    if (n->left && n->right) {
        tree_node *next = n->right;     // takes the place of n
        while (next->left) next = next->left;
        removed_red = next->red;
        child = next->right;
        parent = next->up;
        if (parent == n) {
            parent = next;
        } else {
            replace(next, child, head);
            next->right = n->right;
            next->right->up = next;
        }
        replace(n, next, head);
        next->left = n->left;
        next->left->up = next;
        next->red = n->red;
    } else {
        removed_red = n->red;
        child = n->left ? n->left : n->right;
        parent = n->up;
        replace(n, child, head);
    }
    if (removed_red) return;
    while (child != head.up && (!child || !child->red)) {
        bool side = child == parent->left;
        tree_node *s = side ? parent->right : parent->left;     // exists: its side has more black nodes
        if (s->red) {
            s->red = false;
            parent->red = true;
            rotate(parent, side, head);
            s = side ? parent->right : parent->left;
        }
        tree_node *near = side ? s->left : s->right, *far = side ? s->right : s->left;
        if ((!near || !near->red) && (!far || !far->red)) {
            s->red = true;
            child = parent;
            parent = child->up;
            continue;
        }
        if (!far || !far->red) {
            near->red = false;
            s->red = true;
            rotate(s, !side, head);
            far = s;
            s = near;
        }
        s->red = parent->red;
        parent->red = false;
        far->red = false;
        rotate(parent, side, head);
        break;
    }
    if (child) child->red = false;
}

} // namespace std::__cxx
