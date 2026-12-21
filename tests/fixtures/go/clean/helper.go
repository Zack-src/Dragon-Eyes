package main

type server struct{ port int }

// Appelée depuis un autre fichier du même paquet.
func helper(value int) int {
	return value * 2
}

func (s *server) start() {
	s.listen()
}

func (s *server) listen() {}
