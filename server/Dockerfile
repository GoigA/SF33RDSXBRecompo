FROM alpine:3.21 AS builder

RUN apk add --no-cache gcc musl-dev

WORKDIR /src
COPY src/port/relay_wire.h src/port/relay_wire.c src/port/
COPY src/port/net_wire.h src/port/net_wire.c src/port/
COPY src/port/pad.h src/port/
COPY server/sf33_relay.c server/

RUN gcc -O2 -std=c11 -Wall -Wextra -Werror -static \
    -Isrc server/sf33_relay.c src/port/relay_wire.c src/port/net_wire.c \
    -o /sf33-relay

FROM scratch
COPY --from=builder /sf33-relay /sf33-relay
EXPOSE 33135/udp 33135/tcp
ENTRYPOINT ["/sf33-relay"]
CMD ["-p", "33135", "--http-port", "33135"]
