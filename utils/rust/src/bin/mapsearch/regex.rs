// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 uHexen2 developers
// Copyright (C) 2026 Hexenwail contributors.

//! Whole-string, byte-oriented regular expressions in MapSearch's dialect.
//! Both the compiler and the backtracker use explicit stacks: even nested
//! groups and long repetitions don't depend on the platform's stack size.

const MAX_DEPTH: usize = 4000;
const MAX_STEPS: usize = 4_000_000;

#[derive(Default)]
struct Class([u64; 4]);

impl Class {
    fn insert(&mut self, c: u8) {
        self.0[usize::from(c / 64)] |= 1 << (c % 64);
    }

    fn contains(&self, c: u8) -> bool {
        self.0[usize::from(c / 64)] & (1 << (c % 64)) != 0
    }

    fn shorthand(&mut self, letter: u8) -> bool {
        let kind = letter.to_ascii_lowercase();
        if !matches!(kind, b'd' | b'w' | b's') {
            return false;
        }
        for c in 0..=u8::MAX {
            let member = match kind {
                b'd' => c.is_ascii_digit(),
                b'w' => c == b'_' || c.is_ascii_alphanumeric(),
                _ => super::space(c),
            };
            if member != letter.is_ascii_uppercase() {
                self.insert(c);
            }
        }
        true
    }
}

type Link = Option<usize>;

enum Atom {
    Literal(u8),
    Any,
    Start,
    End,
    Class(Class),
    Alternation(Vec<Link>),
    Repeat {
        child: usize,
        min: usize,
        max: usize,
        greedy: bool,
    },
}

struct Node {
    atom: Atom,
    next: Link,
}

#[derive(Default)]
struct Group {
    branches: Vec<Link>,
    first: Link,
    last: Link,
}

struct Parser<'a> {
    pattern: &'a [u8],
    pos: usize,
    ignore_case: bool,
    nodes: Vec<Node>,
}

impl Parser<'_> {
    fn peek(&self) -> Option<u8> {
        self.pattern.get(self.pos).copied()
    }

    fn take(&mut self, c: u8) -> bool {
        if self.peek() == Some(c) {
            self.pos += 1;
            true
        } else {
            false
        }
    }

    fn add(&mut self, atom: Atom) -> usize {
        let idx = self.nodes.len();
        self.nodes.push(Node { atom, next: None });
        idx
    }

    fn literal(&mut self) -> Result<u8, String> {
        let escaped = self.take(b'\\');
        let c = self.peek().ok_or("trailing backslash at the end of the pattern")?;
        self.pos += 1;
        if !escaped {
            return Ok(c);
        }
        Ok(match c {
            b't' => b'\t',
            b'n' => b'\n',
            b'r' => b'\r',
            b'f' => 12,
            b'v' => 11,
            b'0' => 0,
            _ => c,
        })
    }

    fn shorthand(&mut self, class: &mut Class) -> bool {
        if let [b'\\', c, ..] = self.pattern[self.pos..] {
            if class.shorthand(c) {
                self.pos += 2;
                return true;
            }
        }
        false
    }

    fn class(&mut self) -> Result<Atom, String> {
        let mut class = Class::default();
        let negate = self.take(b'^');
        // ']' in the first position is literal, as in [][].
        let first = self.pos;
        while self.peek().is_some() && (self.pos == first || self.peek() != Some(b']')) {
            if self.shorthand(&mut class) {
                continue;
            }
            let lo = self.literal()?;
            let mut hi = lo;
            if matches!(self.pattern[self.pos..], [b'-', c, ..] if c != b']') {
                self.pos += 1;
                hi = self.literal()?;
                if hi < lo {
                    return Err(format!("reversed range in [...] at offset {}", self.pos));
                }
            }
            for c in lo..=hi {
                class.insert(c);
                if self.ignore_case {
                    class.insert(c.to_ascii_uppercase());
                    class.insert(c.to_ascii_lowercase());
                }
            }
        }
        if !self.take(b']') {
            return Err("unterminated [ in the pattern".into());
        }
        if negate {
            class.0 = class.0.map(|bits| !bits);
        }
        Ok(Atom::Class(class))
    }

    fn count(&mut self) -> Option<usize> {
        let start = self.pos;
        let mut n = 0;
        while let Some(c @ b'0'..=b'9') = self.peek() {
            n = (n * 10 + usize::from(c - b'0')).min(100_000);
            self.pos += 1;
        }
        (self.pos > start).then_some(n)
    }

    fn braces(&mut self) -> Option<(usize, usize)> {
        let min = self.count()?;
        let max = if !self.take(b',') {
            min
        } else if self.peek() == Some(b'}') {
            usize::MAX
        } else {
            self.count()?
        };
        self.take(b'}').then_some((min, max))
    }

    fn quantified(&mut self, atom: Atom) -> Result<usize, String> {
        let mut child = self.add(atom);
        loop {
            let (min, max) = if self.take(b'*') {
                (0, usize::MAX)
            } else if self.take(b'+') {
                (1, usize::MAX)
            } else if self.take(b'?') {
                (0, 1)
            } else if self.take(b'{') {
                let start = self.pos - 1;
                let Some(range) = self.braces() else {
                    self.pos = start; // not a count, so '{' is literal
                    break;
                };
                range
            } else {
                break;
            };
            if min > max {
                return Err(format!("{{{min},{max}}}: the minimum exceeds the maximum"));
            }
            let greedy = !self.take(b'?');
            child = self.add(Atom::Repeat { child, min, max, greedy });
        }
        Ok(child)
    }

    fn finish(&mut self, mut group: Group) -> Link {
        if group.branches.is_empty() {
            return group.first;
        }
        group.branches.push(group.first);
        Some(self.add(Atom::Alternation(group.branches)))
    }

    fn parse(&mut self) -> Result<Link, String> {
        let mut parents = Vec::new();
        let mut group = Group::default();
        while let Some(c) = self.peek() {
            self.pos += 1;
            let atom = match c {
                b'(' => {
                    if self.take(b'?') && !self.take(b':') {
                        return Err("(?...) constructs are not supported".into());
                    }
                    parents.push(std::mem::take(&mut group));
                    continue;
                }
                b'|' => {
                    group.branches.push(group.first.take());
                    group.last = None;
                    continue;
                }
                b')' => {
                    let inner = self.finish(group);
                    group = parents.pop().ok_or("unbalanced ) in the pattern")?;
                    Atom::Alternation(vec![inner])
                }
                b'[' => self.class()?,
                b'.' => Atom::Any,
                b'^' => Atom::Start,
                b'$' => Atom::End,
                _ => {
                    self.pos -= 1;
                    let mut class = Class::default();
                    if c == b'\\' && self.shorthand(&mut class) {
                        Atom::Class(class)
                    } else {
                        Atom::Literal(self.literal()?)
                    }
                }
            };
            let idx = self.quantified(atom)?;
            if let Some(last) = group.last {
                self.nodes[last].next = Some(idx);
            } else {
                group.first = Some(idx);
            }
            group.last = Some(idx);
        }
        if !parents.is_empty() {
            return Err("unbalanced ( in the pattern".into());
        }
        Ok(self.finish(group))
    }
}

#[derive(Clone, Copy)]
enum Task {
    Sequence(Link),
    Branch(usize, usize),
    Repeat { node: usize, count: usize, start: usize },
}

#[derive(Clone, Copy)]
struct State {
    task: Task,
    pos: usize,
    depth: usize,
    tail: Link,
}

#[derive(Default)]
struct Backtrack {
    tails: Vec<(Task, Link)>,
    choices: Vec<(State, usize)>,
}

impl Backtrack {
    fn push_tail(&mut self, state: &mut State, task: Task) {
        self.tails.push((task, state.tail));
        state.tail = Some(self.tails.len() - 1);
    }

    fn save(&mut self, state: State) {
        self.choices.push((state, self.tails.len()));
    }

    fn restore(&mut self) -> Option<State> {
        let (state, len) = self.choices.pop()?;
        self.tails.truncate(len);
        Some(state)
    }
}

pub(super) struct Regex {
    nodes: Vec<Node>,
    head: Link,
    ignore_case: bool,
    stack: Backtrack,
}

impl Regex {
    pub fn compile(pattern: &[u8], ignore_case: bool) -> Result<Self, String> {
        let mut parser = Parser { pattern, ignore_case, pos: 0, nodes: Vec::new() };
        let head = parser.parse()?;
        Ok(Self { nodes: parser.nodes, head, ignore_case, stack: Backtrack::default() })
    }

    pub fn matches(&mut self, text: &[u8]) -> bool {
        let stack = &mut self.stack;
        stack.tails.clear();
        stack.choices.clear();
        let mut steps = 0;
        let mut state = State { task: Task::Sequence(self.head), pos: 0, depth: 0, tail: None };
        loop {
            match state.task {
                Task::Sequence(None) => {
                    if let Some(tail) = state.tail {
                        (state.task, state.tail) = stack.tails[tail];
                        continue;
                    }
                    if state.pos == text.len() {
                        return true;
                    }
                }
                Task::Sequence(Some(idx)) => {
                    steps += 1;
                    if steps <= MAX_STEPS && state.depth < MAX_DEPTH {
                        state.depth += 1;
                        let node = &self.nodes[idx];
                        let c = text.get(state.pos);
                        let hit = match &node.atom {
                            Atom::Literal(lit) => c.is_some_and(|x| {
                                x == lit || self.ignore_case && x.eq_ignore_ascii_case(lit)
                            }),
                            Atom::Any => c.is_some(),
                            Atom::Class(class) => c.is_some_and(|&x| class.contains(x)),
                            Atom::Start => state.pos == 0,
                            Atom::End => c.is_none(),
                            Atom::Alternation(_) => {
                                if node.next.is_some() {
                                    stack.push_tail(&mut state, Task::Sequence(node.next));
                                }
                                state.task = Task::Branch(idx, 0);
                                continue;
                            }
                            Atom::Repeat { .. } => {
                                state.task = Task::Repeat { node: idx, count: 0, start: 0 };
                                continue;
                            }
                        };
                        if hit {
                            if !matches!(node.atom, Atom::Start | Atom::End) {
                                state.pos += 1;
                            }
                            state.task = Task::Sequence(node.next);
                            continue;
                        }
                    }
                }
                Task::Branch(idx, branch) => {
                    let Atom::Alternation(branches) = &self.nodes[idx].atom else { unreachable!() };
                    if branch + 1 < branches.len() {
                        stack.save(State { task: Task::Branch(idx, branch + 1), ..state });
                    }
                    state.task = Task::Sequence(branches[branch]);
                    continue;
                }
                Task::Repeat { node, count, start } => {
                    steps += 1;
                    if steps <= MAX_STEPS {
                        let Atom::Repeat { child, min, max, greedy } = self.nodes[node].atom else {
                            unreachable!()
                        };
                        state.task = Task::Sequence(self.nodes[node].next);
                        // An empty iteration must not start another iteration.
                        if count == max || (count != 0 && state.pos == start) {
                            continue;
                        }
                        if greedy && count >= min {
                            stack.save(state);
                        }
                        let mut again = State { task: Task::Sequence(Some(child)), ..state };
                        let tail = Task::Repeat { node, count: count + 1, start: state.pos };
                        stack.push_tail(&mut again, tail);
                        if !greedy && count >= min {
                            stack.save(again);
                        } else {
                            state = again;
                        }
                        continue;
                    }
                }
            }
            let Some(saved) = stack.restore() else { return false };
            state = saved;
        }
    }
}
