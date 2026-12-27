/* SPDX-License-Identifier: GPL-2.0-or-later
 * Client/listen-only control cases. Never linked in h2ded. */
void Cmd_ForwardToServer(void) { puts("forward"); }
void Key_SetDest(keydest_t dest) { CHECK(dest == key_menu); puts("menu"); }
void SCR_UpdateScreen(void) { puts("refresh"); }
void SCR_LoadingTick(void) { puts("tick"); }
void SCR_SetLoadingStatus(const char *fmt, ...)
{
	va_list ap;
	printf("status ");
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
}
void SCR_SetLoadingRetry(const char *fmt, ...)
{
	va_list ap;
	printf("retry ");
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
}
double SetNetTime(void)
{
	net_time += 0.5;
	printf("time %.2f\n", net_time);
	return net_time;
}
static qsocket_t *dial(const char *host, int attempts, const char *reason)
{
	m_state = m_none;
	m_return_onerror = true;
	m_return_reason[0] = 0;
	writes = connects = 0;
	qsocket_t *s = driver->Connect(host);
	snapshot(s);
	printf("menu %d %d %d '%s'\n", m_state, m_return_onerror, net_connect_no_response, m_return_reason);
	CHECK(head == tail && writes == attempts);
	if (attempts) expect(&output, WIRE(CONNECT));
	if (reason) {
		CHECK(!s && !strcmp(m_return_reason, reason));
		CHECK(!net_activeSockets && opens == closes);
	} else {
		CHECK(s && !m_return_onerror && !net_connect_no_response);
		CHECK(s->landriver == 2 && s->lastMessageTime == net_time);
	}
	return s;
}
static void connections(void)
{
	dial("missing", 0, "");
	open_fails = 1;
	dial("remote", 0, "");
	open_fails = 0;
	qsocket_t *available = net_freeSockets;
	net_freeSockets = NULL;
	dial("remote", 0, "");
	net_freeSockets = available;
	connect_fails = 1;
	dial("remote", 0, "");
	connect_fails = 0;
	dial("remote", 3, "No Response");
	CHECK(net_connect_no_response && m_state == m_slist);
	enqueue(server, NULL, -1);
	dial("remote", 1, "Network Error");
	enqueue(server, WIRE("\x80\0\0\x2a\x82" "abcdefghijklmnopqrstuvwxyz0123456789\0"));
	dial("remote", 1, "abcdefghijklmnopqrstuvwxyz01234");
	CHECK(!net_connect_no_response);
	enqueue(server, WIRE(RULE_REPLY));
	dial("remote", 1, "Bad Response");
	enqueue(server, WIRE(ACCEPT));
	connect_fails = 2;
	dial("remote", 1, "Connect to Game failed");
	connect_fails = 0;
	enqueue(address(1, 26901), WIRE(ACCEPT));
	enqueue(server, WIRE("bad"));
	enqueue(server, WIRE("\xff\xff\xff\xff"));
	enqueue(server, WIRE("\0\0\0\5\1"));
	enqueue(server, WIRE("\x80\0\0\6\1"));
	enqueue(server, WIRE(ACCEPT));
	qsocket_t *s = dial("remote", 2, NULL);
	CHECK(port_of(&s->addr) == 0x1234);
	NET_Close(s);
	/* Valid framing but truncated port: the native reader returns -1. */
	enqueue(server, WIRE("\x80\0\0\5\x81"));
	s = dial("remote", 1, NULL);
	CHECK(port_of(&s->addr) == 65535);
	NET_Close(s);
}

/* Drive a separate listen server with the frozen CONNECT/ACCEPT wire contract,
 * sharing neither its static callbacks nor net_message, clock or socket lists.
 * A local datagram pair carries the actual packets, not re-encoded fields. */
static int wire;
static int peer_read(sys_socket_t fd, byte *buf, int len, struct qsockaddr *from)
{
	CHECK(fd == 22);
	*from = client;
	int n = recv(wire, buf, len, 0);
	CHECK(n == sizeof(CONNECT) - 1 && !memcmp(buf, CONNECT, n));
	return n;
}
static int peer_write(sys_socket_t fd, byte *buf, int len, struct qsockaddr *to)
{
	CHECK(fd == 22 && !compare(to, &client));
	return send(wire, buf, len, 0);
}
static int exchange(sys_socket_t fd, byte *buf, int len, struct qsockaddr *to)
{
	char bytes[512];
	CHECK(!compare(to, &server));
	write_packet(fd, buf, len, to);
	CHECK(send(wire, buf, len, 0) == len);
	int n = recv(wire, bytes, sizeof(bytes), 0);
	CHECK(n > 0);
	/* Lose the first ACCEPT. A retry must return the same game port. */
	CHECK(n == sizeof(ACCEPT) - 1 && !memcmp(bytes, ACCEPT, n));
	if (writes == 2) enqueue(server, bytes, n);
	return len;
}
static void child_passed(pid_t pid, int code)
{
	int status;
	CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == code);
}
static void retry_peer(void)
{
	int pair[2];
	CHECK(!socketpair(AF_UNIX, SOCK_DGRAM, 0, pair));
	fflush(stdout);
	pid_t pid = fork();
	CHECK(pid >= 0);
	if (!pid) {
		alarm(10);
		CHECK(freopen("/dev/null", "w", stdout));
		close(pair[0]);
		wire = pair[1];
		net_landrivers[2] = LAN(2);
		net_landrivers[2].Read = peer_read;
		net_landrivers[2].Write = peer_write;
		initialize(4, 0);
		driver->Listen(true);
		qsocket_t *s = driver->CheckNewConnections();
		CHECK(s && !compare(&s->addr, &client));
		CHECK(!driver->CheckNewConnections() && net_activeSockets == s);
		NET_Close(s);
		driver->Shutdown();
		CHECK(!net_activeSockets && opens == closes);
		_exit(0);
	}
	close(pair[1]);
	wire = pair[0];
	net_landrivers[2].Write = exchange;
	qsocket_t *s = dial("remote", 2, NULL);
	CHECK(port_of(&s->addr) == 0x1234);
	NET_Close(s);
	net_landrivers[2].Write = write_packet;
	close(wire);
	child_passed(pid, 0);
}

static void cache(void)
{
	for (int i = 0; i < hostCacheCount; ++i) {
		hostcache_t *h = &hostcache[i];
		printf("cache %d %s %s %s %d %d %d %d %s\n", i, h->name, h->map, h->cname,
		       h->users, h->maxusers, h->driver, h->ldriver, text_of(&h->addr));
	}
	snapshot(NULL);
}
static void advertise(int host, int version)
{
	frame_t *f = enqueue(server, WIRE(INFO));
	f->bytes[12] = '0' + host;
	f->bytes[f->len - 1] = version;
}
static void discovery(void)
{
	enqueue(address(9, 26901), WIRE(INFO));
	enqueue(server, WIRE("bad"));
	enqueue(server, WIRE("\xff\xff\xff\xff"));
	enqueue(server, WIRE("\x80\0\0\6\1"));
	enqueue(server, WIRE(ACCEPT));
	enqueue(server, WIRE(INFO));
	enqueue(server, WIRE(INFO));
	advertise(2, 5);
	advertise(3, 5);
	advertise(4, 4);
	writes = 0;
	driver->SearchForHosts(true);
	cache();
	CHECK(writes == 1 && head == tail && hostCacheCount == 4);
	CHECK(!strcmp(hostcache[0].name, "Tower") && !strcmp(hostcache[1].name, "Tower0"));
	CHECK(!strcmp(hostcache[2].name, "Tower1") && !strcmp(hostcache[3].name, "*Tower"));
	for (int i = 5; i <= 9; ++i) advertise(i, 5);
	driver->SearchForHosts(false);
	cache();
	CHECK(hostCacheCount == HOSTCACHESIZE && head == tail);
	driver->SearchForHosts(true);
	CHECK(writes == 1);
}

void SchedulePollProcedure(PollProcedure *pp, double offset)
{
	printf("schedule %.17g\n", offset);
	CHECK(pp->procedure && (offset == 0.1 || offset == 0.05));
	pp->nextTime = net_time + offset;
	PollProcedure **link = &pending;
	while (*link && (*link)->nextTime < pp->nextTime) link = &(*link)->next;
	pp->next = *link;
	*link = pp;
}
static void poll_one(void)
{
	PollProcedure *pp = pending;
	CHECK(pp);
	pending = pp->next;
	net_time = pp->nextTime;
	printf("poll %.3f\n", net_time);
	pp->procedure(pp->arg);
	snapshot(NULL);
}
static void drain(int count)
{
	for (int i = 0; i < count; ++i) poll_one();
	CHECK(!pending);
}
static void queries(void)
{
	command("test", "unknown");
	command("test2", "unknown");
	open_fails = 1;
	command("test", "remote");
	command("test2", "remote");
	open_fails = 0;
	CHECK(!pending);
	writes = 0;
	command("test2", "Tower0");
	command("test2", "remote");
	CHECK(writes == 1 && output.addr.qsa_data[5] == 2);
	expect(&output, WIRE(RULE));
	/* Stagger the polls: no dependence on rounding of 0.05 + 0.05. */
	net_time += 0.025;
	writes = 0;
	command("test", "tOwEr");
	command("test", "remote");
	CHECK(writes == 3 && !compare(&output.addr, &server));
	poll_one(); /* no reply yet */
	enqueue(address(4, 1111), WIRE(RULE_REPLY));
	poll_one();
	expect(&output, WIRE("\x80\0\0\x0f\4fraglimit\0"));
	CHECK(port_of(&output.addr) == 1111);
	/* An unexpected player response is fatal, unlike a rule error. */
	fflush(stdout);
	pid_t pid = fork();
	CHECK(pid >= 0);
	if (!pid) {
		expected_fatal = "Unexpected response to Player Info request\n";
		enqueue(server, WIRE(RULE_REPLY));
		poll_one();
		_exit(1);
	}
	child_passed(pid, 77);
	puts("fatal Unexpected response to Player Info request");
	enqueue(server, WIRE(PLAYER_REPLY));
	enqueue(server, WIRE(PLAYER_REPLY));
	enqueue(server, WIRE("\x80\0\0\6\1"));
	poll_one();
	enqueue(server, WIRE(END_RULES));
	poll_one();
	drain(19);
	CHECK(opens == closes && head == tail);
	command("test2", "remote");
	enqueue(server, WIRE(ACCEPT));
	drain(1);
	command("test2", "remote");
	enqueue(server, WIRE("\xff\xff\xff\xff"));
	drain(1);
	/* A cached name from a different upper driver must not be used. */
	hostcache[0].driver = 0;
	command("test", "Tower");
	CHECK(!pending);
	writes = 0;
	command("test", "remote");
	CHECK(writes == MAX_CLIENTS);
	command("test2", "remote");
	driver->Shutdown();
	CHECK(!net_landrivers[2].initialized && pending);
	enqueue(server, WIRE(END_RULES));
	drain(21);
}
